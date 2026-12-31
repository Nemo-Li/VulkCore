#include "vulkcore/Render/RenderExtract.hpp"
#include "vulkcore/Renderer/Frustum.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <unordered_map>
#include <utility>

namespace VulkCore {

bool isWaterShaderConfiguration(const ShaderConfiguration& configuration) {
    const auto& fragment = configuration.shader(ShaderStage::Fragment);
    return fragment == "shader_water.frag" || fragment.starts_with("shader_water_");
}

bool isTransparentMaterial(const MaterialData& material) {
    return material.blendMode != MaterialData::BlendMode::Opaque;
}

// Unknown vertex displacement must never eliminate a draw or its snapshot.
static std::optional<TerrainChunkBounds> drawBounds(const MeshPart& part, const MaterialData& material) {
    const auto& stages = material.shaderConfiguration;
    if (!part.terrainBounds || !stages.shader(ShaderStage::TessellationControl).empty() ||
        !stages.shader(ShaderStage::TessellationEvaluation).empty() ||
        !stages.shader(ShaderStage::Geometry).empty()) return std::nullopt;
    const auto& vertex = stages.shader(ShaderStage::Vertex);
    if (vertex == "shader_terrain.vert") return part.terrainBounds;
    if (vertex != "shader_water.vert" || !isWaterShaderConfiguration(stages)) return std::nullopt;

    // shader_water.vert displaces along a unit normal. The three travelling
    // waves sum to 1 and the clamped turbulence adds at most another 0.2.
    const auto& water = material.waterShaderSettings;
    const float height = material.customParameters ? material.shaderParameters1.z : water.waveHeight;
    const float strength = material.customParameters ? material.shaderParameters0.w : water.flowStrength;
    const float pad = 1.201f * std::max(height, 0.f) * std::max(strength, 0.f);
    if (!std::isfinite(pad)) return std::nullopt;
    return TerrainChunkBounds{part.terrainBounds->minimum - pad, part.terrainBounds->maximum + pad};
}

void RenderWorldView::bindSceneMesh(const MeshData& mesh) {
    parts = mesh.parts;
    materials = mesh.materials;
    // Most scenes have few overrides. Only index the affected subtrees.
    // Rebuild on extraction so edits and scene replacement need no invalidation.
    std::unordered_map<std::uint32_t, std::uint32_t> overrides;
    const auto visit = [&](const auto& self, const ModelNode& node, std::int32_t inherited) -> void {
        if (node.materialOverride >= 0) inherited = node.materialOverride;
        if (inherited >= 0 && static_cast<std::size_t>(inherited) < materials.size())
            overrides.try_emplace(node.nodeId, static_cast<std::uint32_t>(inherited));
        for (const auto& child : node.children) self(self, child, inherited);
    };
    visit(visit, mesh.hierarchy, -1);
    for (const auto& root : mesh.additionalNodes) visit(visit, root, -1);
    if (overrides.empty()) {
        material = [](const MeshPart& part) { return part.materialIndex; };
    } else {
        material = [table = std::move(overrides)](const MeshPart& part) {
            const auto it = table.find(part.nodeId);
            return it == table.end() ? part.materialIndex : it->second;
        };
    }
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
    packet.skinning = storage.skinning;
    packet.skinMatrices = storage.skinMatrices;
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
        DrawItem item{part.indexRange(0), index, part.nodeId, world.transform(part.nodeId),
            grassLod, drawBounds(part, material)};
        if (item.bounds && !part.terrainSections.empty() &&
            material.shaderConfiguration.shader(ShaderStage::Vertex) == "shader_terrain.vert" &&
            material.shaderConfiguration.shader(ShaderStage::Fragment) == "shader_terrain.frag") {
            item.terrainSections = part.terrainSections;
        }
        // The light sees off-camera geometry that can still occlude visible surfaces.
        // Skip dense vegetation and decorative ground cards in the shadow cascades.
        if (world.shadows && part.nodeId != world.sunNode && part.nodeId != world.roadNode &&
            (!grassLod || *grassLod == GrassLod::FlowerCard || *grassLod == GrassLod::YellowFlowerCard)) {
            storage.casters.push_back(item);
        }
        const bool terrain = part.terrainBounds &&
            (part.nodeId < kWaterChunkNodeBase || part.nodeId >= kGrassSceneNodeId);
        if (terrain) ++packet.terrainCandidates;
        if (world.cullTerrain && packet.clipFromScene && item.bounds &&
            isOutsideVulkanFrustum(*packet.clipFromScene * item.transform,
                                   item.bounds->minimum, item.bounds->maximum)) {
            if (terrain) ++packet.terrainCulled;
            continue;
        }
        const bool readsOpaque = material.samplesOpaqueScene || waterShader;
        auto& queue = readsOpaque || isTransparentMaterial(material) ? storage.transparent : storage.opaque;
        if (!item.terrainSections.empty() && world.cullTerrain && packet.clipFromScene) {
            // Reuse one visibility result for both the snapshot and HDR draws.
            const auto clip = *packet.clipFromScene * item.transform;
            const auto sections = item.terrainSections;
            item.terrainSections = {};
            visibleTerrainRanges(sections, [&](const TerrainChunkBounds& box) {
                return isOutsideVulkanFrustum(clip, box.minimum, box.maximum);
            }, [&](MeshIndexRange range) {
                item.indices = range;
                queue.push_back(item);
                packet.needsOpaqueSnapshot |= readsOpaque;
            });
            continue;
        }
        packet.needsOpaqueSnapshot |= readsOpaque;
        queue.push_back(item);
        if (grassLod && item.transform == glm::mat4(1.0f)) {
            const auto slot = static_cast<std::size_t>(*grassLod);
            if (slot < kGrassLodSlotCount) packet.activeGrassLods[slot] = true;
        }
    }
    if (!world.forest.empty() || !world.placements.empty() || !world.props.empty()) {
        const auto queueInstance = [&](const ForestInstance& tree, auto& lodCounts, bool placed) {
            if (world.severed && world.severed(tree)) return;
            if (tree.modelIndex >= world.models.size() || tree.fixedLod.value_or(0) >= lodCounts.size()) return;
            const auto& model = world.models[tree.modelIndex];
            const bool visible = !packet.clipFromScene || !isOutsideVulkanFrustum(*packet.clipFromScene * tree.transform,
                model.bounds.minimum, model.bounds.maximum);
            const auto center = placed ? (model.bounds.minimum + model.bounds.maximum) * 0.5f : glm::vec3(0.0f);
            const float distance = glm::distance(packet.worldEye, glm::vec3(tree.transform * glm::vec4(center, 1.0f)));
            const std::size_t lod = tree.fixedLod.value_or(
                distance < kForestLod1Distance ? 0 : distance < kForestLod2Distance ? 1 : 2);
            if (visible) ++lodCounts[lod];
            // Match the horizontal switch in shader_grass.vert. When the
            // woods layer is disabled, keep the original tree and its shadow.
            if (model.billboard && packet.activeGrassLods[static_cast<std::size_t>(GrassLod::DistantWoods)]) {
                const auto delta = packet.worldEye - glm::vec3(tree.transform[3]);
                if (glm::length(glm::vec2(delta.x, delta.z)) >= kTreeBillboardDistance) return;
            }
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
    for (const auto& item : world.fragments) {
        if (item.materialIndex >= world.materials.size() || item.materialIndex >= world.materialSlots) continue;
        const auto& material = world.materials[item.materialIndex];
        if (world.shadows) storage.casters.push_back(item);
        if (item.bounds && packet.clipFromScene && isOutsideVulkanFrustum(*packet.clipFromScene * item.transform,
                item.bounds->minimum, item.bounds->maximum)) continue;
        auto& queue = isTransparentMaterial(material) || material.samplesOpaqueScene ? storage.transparent : storage.opaque;
        queue.push_back(item);
        packet.needsOpaqueSnapshot |= material.samplesOpaqueScene;
    }
    packet.opaque = storage.opaque;
    packet.transparent = storage.transparent;
    packet.casters = storage.casters;
    return packet;
}

} // namespace VulkCore
