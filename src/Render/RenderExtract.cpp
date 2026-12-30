#include "vulkcore/Render/RenderExtract.hpp"
#include "vulkcore/Renderer/Frustum.hpp"
#include <glm/gtc/matrix_transform.hpp>

namespace VulkCore {

bool isWaterShaderConfiguration(const ShaderConfiguration& configuration) {
    const auto& fragment = configuration.shader(ShaderStage::Fragment);
    return fragment == "shader_water.frag" || fragment.starts_with("shader_water_");
}

bool isTransparentMaterial(const MaterialData& material) {
    return material.blendMode != MaterialData::BlendMode::Opaque;
}

static PreviewPacket extractPreview(const PreviewView& preview, FrameStorage& storage) {
    const auto& model = preview.mesh.hierarchy.children.at(preview.modelIndex);
    const double radius = glm::length(glm::dvec3(model.boundsMaximum) - glm::dvec3(model.boundsMinimum)) * 0.5;
    const auto center = model.boundsMinimum * 0.5f + model.boundsMaximum * 0.5f;
    const auto scale = static_cast<float>(1.0 / std::max(1e-9, radius));
    UniformBufferObject uniform;
    uniform.model = glm::scale(glm::mat4(1.0f), glm::vec3(scale)) * glm::translate(glm::mat4(1.0f), -center);
    uniform.view = glm::lookAt(preview.camera, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    uniform.projection = glm::perspectiveRH_ZO(glm::radians(preview.fov), preview.aspect, 0.03f, 100.0f);
    uniform.projection[1][1] *= -1.0f;
    uniform.ambientLight = glm::vec4(0.45f, 0.47f, 0.48f, 1.0f);
    uniform.cameraPosition = glm::vec4(preview.camera, scale);
    const auto collect = [&](const auto& self, const ModelNode& node) -> void {
        for (auto index : node.meshPartIndices) {
            const auto& part = preview.mesh.parts.at(index);
            if (part.materialIndex < preview.mesh.materials.size()) storage.previewDraws.push_back(&part);
        }
        for (const auto& child : node.children) self(self, child);
    };
    collect(collect, model);
    return {uniform, preview.mesh.materials, storage.previewDraws};
}

RenderPacket RenderExtract::extract(const RenderWorldView& world, FrameStorage& storage, RenderPacket packet) {
    packet.materials = world.materials;
    packet.patches = storage.patches;
    if (world.preview) packet.preview = extractPreview(*world.preview, storage);
    // Fade billboards from 45° to 60° below the horizon and skip their draw past the cutoff.
    // Both meadow styles use triangular blades at all viewing angles.
    packet.grassBillboardVisibility = std::abs(packet.camera.terrainStyle.x) > 0.5f ? 1.0f : 1.0f - glm::smoothstep(
        glm::sin(glm::radians(45.0f)), glm::sin(glm::radians(60.0f)), -world.forwardY
    );
    for (const MeshPart& part : world.parts) {
        const auto grassLod = grassLodForLayer(part.nodeId - kGrassLodNodeBase);
        if (grassLod == GrassLod::CrossCard && packet.grassBillboardVisibility <= 0.0f) continue;
        if ((!grassLod && part.indexCount == 0) || !world.visible(part.nodeId)) continue;
        if (grassLod && (packet.grassRanges.empty() || !world.grassReady ||
            (isGrassVegetation(*grassLod) && !world.bladeAlbedo && !packet.camera.paintedTerrain()) ||
            (*grassLod == GrassLod::TerrainDetail && !world.details))) continue;
        const std::uint32_t index = world.material(part);
        if (index >= world.materials.size() || index >= world.materialSlots) continue;
        const MaterialData& material = world.materials[index];
        if (material.shaderConfiguration.shader(ShaderStage::Vertex).starts_with("shader_grass")
            != grassLod.has_value()) continue;
        if (part.nodeId == world.roadNode && world.separateRoad) continue;
        const bool waterShader = isWaterShaderConfiguration(material.shaderConfiguration);
        if (!world.water && waterShader) continue;
        if (material.transitionOpacity && packet.transitionEnabled &&
            (packet.transitionProgress < material.transitionVisibleFrom ||
             packet.transitionProgress > material.transitionVisibleUntil)) continue;
        const DrawItem item{part.indexRange(0), index, part.nodeId, world.transform(part.nodeId),
            grassLod, part.terrainBounds};
        // The light sees off-camera geometry that can still occlude visible surfaces.
        // Skip dense vegetation and decorative ground cards in the shadow cascades.
        if (world.shadows && part.nodeId != world.sunNode && part.nodeId != world.roadNode &&
            (!grassLod || *grassLod == GrassLod::FlowerCard || *grassLod == GrassLod::YellowFlowerCard)) {
            storage.casters.push_back(item);
        }
        if (const auto& bounds = part.terrainBounds) {
            ++packet.terrainCandidates;
            // The terrain shader applies the same transform as the CPU test.
            // Other geometry stages may displace vertices beyond these bounds.
            const auto& shaders = material.shaderConfiguration;
            if (world.cullTerrain && packet.clipFromScene &&
                shaders.shader(ShaderStage::Vertex) == "shader_terrain.vert" &&
                shaders.shader(ShaderStage::TessellationControl).empty() &&
                shaders.shader(ShaderStage::TessellationEvaluation).empty() &&
                shaders.shader(ShaderStage::Geometry).empty() &&
                isOutsideVulkanFrustum(
                    *packet.clipFromScene * item.transform,
                    bounds->minimum,
                    bounds->maximum
                )) {
                ++packet.terrainCulled;
                continue;
            }
        }
        const bool readsOpaque = material.samplesOpaqueScene || waterShader;
        packet.needsOpaqueSnapshot |= readsOpaque;
        auto& queue = readsOpaque || isTransparentMaterial(material) ? storage.transparent : storage.opaque;
        queue.push_back(item);
        if (grassLod && item.transform == glm::mat4(1.0f)) {
            const auto slot = static_cast<std::size_t>(*grassLod);
            if (slot < kGrassLodSlotCount) packet.activeGrassLods[slot] = true;
        }
    }
    if (!world.forest.empty() || !world.placements.empty() || !world.props.empty()) {
        const auto queueInstance = [&](const ForestInstance& tree, auto& lodCounts, bool placed) {
            if (tree.modelIndex >= world.models.size() || tree.fixedLod.value_or(0) >= lodCounts.size()) return;
            const auto& model = world.models[tree.modelIndex];
            const bool visible = !packet.clipFromScene || !isOutsideVulkanFrustum(*packet.clipFromScene * tree.transform,
                model.bounds.minimum, model.bounds.maximum);
            const auto center = placed ? (model.bounds.minimum + model.bounds.maximum) * 0.5f : glm::vec3(0.0f);
            const float distance = glm::distance(packet.worldEye, glm::vec3(tree.transform * glm::vec4(center, 1.0f)));
            const std::size_t lod = tree.fixedLod.value_or(
                distance < kForestLod1Distance ? 0 : distance < kForestLod2Distance ? 1 : 2);
            if (visible) ++lodCounts[lod];
            for (const auto& part : model.parts) {
                const auto materialIndex = part.materialIndex;
                if (materialIndex >= world.materials.size() || materialIndex >= world.materialSlots) continue;
                DrawItem item{part.indexRange(lod), materialIndex, part.nodeId,
                    tree.transform, std::nullopt, model.bounds, true, part.instances};
                if (model.meadowCrown && part.instances.count) {
                    // The atlas quads are shuffled once at generation time. Thin
                    // this stable prefix continuously, even for fixed forest LODs.
                    const float share = glm::mix(1.0f, MeadowTrees::farSprayShare, glm::smoothstep(38.0f, 165.0f, distance));
                    item.instances.count = std::max(1u, static_cast<uint32_t>(part.instances.count * share));
                    item.foliageWidth = glm::inversesqrt(share);
                }
                if (visible) {
                    auto& queue = isTransparentMaterial(world.materials[materialIndex]) ? storage.transparent : storage.opaque;
                    queue.push_back(item);
                }
                if (world.shadows && part.castsShadow) storage.casters.push_back(item);
            }
        };
        for (const auto& tree : world.forest) queueInstance(tree, packet.forestLodCounts, false);
        for (const auto& instance : world.placements) queueInstance(instance, packet.placementLodCounts, true);
        for (const auto& instance : world.props) queueInstance(instance, packet.placementLodCounts, true);
    }
    constexpr auto detailNode = kGrassLodNodeBase + static_cast<std::uint32_t>(GrassLod::TerrainDetail);
    if (!world.detailRanges.empty() && world.visible(detailNode)) {
        for (const auto& range : world.detailRanges) {
            if (range.part >= world.detailParts.size()) continue;
            const auto& part = world.detailParts[range.part];
            if (part.materialIndex >= world.materials.size() || part.materialIndex >= world.materialSlots) continue;
            auto transform = range.transform;
            const bool streamed = range.streamed.count > 0;
            if (streamed) {
                if (std::size_t(range.streamed.first) + range.streamed.count > packet.detailInstances.size()) continue;
            } else {
                // Shrub leaves and stems shrink together at the streaming edge.
                const auto delta = packet.worldEye - glm::vec3(transform[3]);
                const float distance = glm::length(glm::vec2(delta.x, delta.z));
                const float scale = 1.0f - glm::smoothstep(48.0f, 64.0f, distance);
                if (scale < 0.02f) continue;
                transform = glm::scale(transform, glm::vec3(scale));
            }
            const DrawItem item{part.indexRange(0), part.materialIndex, detailNode, transform, std::nullopt,
                range.bounds, true, streamed ? range.streamed : part.instances, streamed};
            if (!packet.clipFromScene || !isOutsideVulkanFrustum(*packet.clipFromScene * transform,
                    range.bounds.minimum, range.bounds.maximum)) {
                auto& queue = isTransparentMaterial(world.materials[part.materialIndex]) ? storage.transparent : storage.opaque;
                queue.push_back(item);
            }
            if (world.shadows && part.castsShadow) storage.casters.push_back(item);
        }
    }
    packet.opaque = storage.opaque;
    packet.transparent = storage.transparent;
    packet.casters = storage.casters;
    return packet;
}

} // namespace VulkCore
