#include "vulkcore/Scene/SceneSerializer.hpp"

#include "ColliderYaml.hpp"
#include <chrono>
#include <fstream>
#include <iomanip>
#include <stdexcept>

namespace VulkCore {
namespace {

bool hasNodeAnimationSettings(const ModelNode& node) {
    return node.rotationAnimationEnabled ||
        node.rotationAnimationInitialDegrees != glm::vec3(0.0f) ||
        node.rotationAnimationSpeedDegrees != glm::vec3(0.0f);
}

void saveNodeTransformSettings(std::ostream& file, const ModelNode& node) {
    if (hasNodeTransformSettings(node)) {
        file << "node_transform " << node.nodeId << ' '
             << node.transformTranslation.x << ' '
             << node.transformTranslation.y << ' '
             << node.transformTranslation.z << ' '
             << node.transformRotationDegrees.x << ' '
             << node.transformRotationDegrees.y << ' '
             << node.transformRotationDegrees.z << ' '
             << node.transformScaleFactor << "\n";
    }
    for (const ModelNode& child : node.children) {
        saveNodeTransformSettings(file, child);
    }
}

void saveNodeRenderSettings(std::ostream& file, const ModelNode& node) {
    if (!node.renderEnabled) {
        file << "node_render " << node.nodeId << " 0\n";
    }
    for (const ModelNode& child : node.children) {
        saveNodeRenderSettings(file, child);
    }
}

void saveNodeAnimationSettings(std::ostream& file, const ModelNode& node) {
    if (hasNodeAnimationSettings(node)) {
        file << "node_animation " << node.nodeId << ' '
             << (node.rotationAnimationEnabled ? 1 : 0) << ' '
             << node.rotationAnimationInitialDegrees.x << ' '
             << node.rotationAnimationInitialDegrees.y << ' '
             << node.rotationAnimationInitialDegrees.z << ' '
             << node.rotationAnimationSpeedDegrees.x << ' '
             << node.rotationAnimationSpeedDegrees.y << ' '
             << node.rotationAnimationSpeedDegrees.z << "\n";
    }
    for (const ModelNode& child : node.children) {
        saveNodeAnimationSettings(file, child);
    }
}

void saveNodeMaterialSettings(
    std::ostream& file,
    const ModelNode& node,
    const MaterialIndexRemap& materialIndexRemap
) {
    if (node.materialOverride >= 0) {
        const auto materialIt = materialIndexRemap.find(
            static_cast<std::size_t>(node.materialOverride)
        );
        if (materialIt != materialIndexRemap.end()) {
            file << "node_material " << node.nodeId << ' '
                 << materialIt->second << "\n";
        }
    }
    for (const ModelNode& child : node.children) {
        saveNodeMaterialSettings(file, child, materialIndexRemap);
    }
}

void saveUserMaterials(
    std::ostream& file,
    const std::filesystem::path& target,
    const std::vector<MaterialData>& materials,
    const MaterialIndexRemap& materialIndexRemap
) {
    for (std::size_t materialIndex = 0; materialIndex < materials.size(); ++materialIndex) {
        const MaterialData& material = materials[materialIndex];
        if (!material.userCreated && !material.userModified) {
            continue;
        }
        const auto remappedIndexIt = materialIndexRemap.find(materialIndex);
        if (remappedIndexIt == materialIndexRemap.end()) {
            continue;
        }
        const std::size_t serializedMaterialIndex = remappedIndexIt->second;
        file << "material " << serializedMaterialIndex << ' '
             << std::quoted(material.name) << ' '
             << material.baseColor.r << ' ' << material.baseColor.g << ' '
             << material.baseColor.b << ' ' << material.baseColor.a << ' '
             << material.metallic << ' ' << material.roughness << ' '
             << material.opacity << ' '
             << static_cast<int>(material.blendMode) << ' '
             << (material.depthWrite ? 1 : 0) << ' '
             << (material.doubleSided ? 1 : 0) << ' '
             << std::quoted(material.embeddedTexture.empty() ? sceneReference(target, material.texturePath) : "@embedded");
        for (const std::string& shaderName : material.shaderConfiguration.shaderNames) {
            file << ' ' << (shaderName.empty() ? "-" : shaderName);
        }
        const WaterShaderSettings& water = material.waterShaderSettings;
        file << ' ' << water.flowDirection.x << ' ' << water.flowDirection.y
             << ' ' << water.flowSpeed << ' ' << water.flowStrength
             << ' ' << water.flowTurbulence << ' ' << water.waveScale
             << ' ' << water.waveHeight
             << ' ' << material.emissionColor.r << ' '
             << material.emissionColor.g << ' ' << material.emissionColor.b << ' '
             << material.emissionStrength << "\n";
        file << "material_textures " << serializedMaterialIndex << ' '
             << std::quoted(sceneReference(target, material.normalTexturePath)) << ' '
             << std::quoted(sceneReference(target, material.specularTexturePath)) << "\n";
    }
}

void saveParticleSystemSettings(
    std::ostream& file,
    std::uint32_t nodeId,
    const std::filesystem::path& target, const ParticleSystemSettings& settings
) {
    file << "particle_system_object " << nodeId << ' '
         << (settings.enabled ? 1 : 0) << ' '
         << (settings.playOnAwake ? 1 : 0) << ' '
         << (settings.looping ? 1 : 0) << ' '
         << settings.maxParticles << ' '
         << settings.duration << ' '
         << settings.emissionRate << ' '
         << settings.startLifetime << ' '
         << settings.lifetimeRandomness << ' '
         << settings.startSpeed << ' '
         << settings.speedRandomness << ' '
         << settings.startSize << ' '
         << settings.endSize << ' '
         << settings.rotationSpeedDegrees << ' '
         << settings.gravityModifier << ' '
         << settings.position.x << ' ' << settings.position.y << ' ' << settings.position.z << ' '
         << settings.emissionDirection.x << ' ' << settings.emissionDirection.y << ' '
         << settings.emissionDirection.z << ' '
         << settings.spreadDegrees << ' '
         << settings.shapeRadius << ' '
         << static_cast<int>(settings.shape) << ' '
         << static_cast<int>(settings.blendMode) << ' '
         << settings.startColor.r << ' ' << settings.startColor.g << ' '
         << settings.startColor.b << ' ' << settings.startColor.a << ' '
         << settings.endColor.r << ' ' << settings.endColor.g << ' '
         << settings.endColor.b << ' ' << settings.endColor.a << ' '
         << std::quoted(sceneReference(target, settings.texturePath)) << '\n';
}

std::filesystem::path collisionName(const std::filesystem::path& target) {
    auto path = target.stem();
    path += ".collisions.yml";
    return path;
}

void writeColliders(const SceneSnapshot& snapshot, const std::filesystem::path& path) {
    std::ofstream out(path);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << std::setprecision(9);
    const auto& doc = snapshot.document;
    const auto& gravity = snapshot.resources.gravityNodeIds;
    bool empty = true;
    for (const auto& model : doc.models) {
        if (model.playerModel) continue;
        const auto id = model.rootNodeId;
        if (const auto it = doc.characterCapsules.find(id); it != doc.characterCapsules.end()) {
            out << id << ": {type: Character, height: " << it->second.height << ", radius: " << it->second.radius << "}\n";
        } else if (const auto shape = doc.staticColliders.find(id); shape != doc.staticColliders.end()) {
            out << id << ": {type: " << collider_yaml::names.at(static_cast<std::size_t>(shape->second)) << "}\n";
        } else if (std::find(gravity.begin(), gravity.end(), id) != gravity.end()) {
            out << id << ": {type: GravityBox}\n";
        } else continue;
        empty = false;
    }
    if (empty) out << "{}\n";
    out.close();
}

std::filesystem::path placementName(const std::filesystem::path& target) {
    auto path = target.stem();
    path += ".placements.yml";
    return path;
}

} // namespace

void SceneSnapshot::write(std::ostream& file, const std::filesystem::path& target) const {
    const auto reference = [&](const std::filesystem::path& path) { return sceneReference(target, path); };
    const auto placementReference = placements.empty() ? std::filesystem::path{} : placementName(target);
    file << "# VulkCore scene\n"
         << std::setprecision(9);
    if (!document.models.empty()) {
        const auto name = collisionName(target).generic_u8string();
        file << "scene_collisions " << std::quoted(std::string(name.begin(), name.end())) << '\n';
    }
    if (!placementReference.empty()) {
        const auto utf8 = placementReference.generic_u8string();
        file << "scene_placements " << std::quoted(std::string(utf8.begin(), utf8.end())) << '\n';
    }
    file << "skybox " << resources.sceneHasSkybox.value_or(false) << ' '
         << std::quoted(reference(std::filesystem::path(std::u8string(resources.skyboxImage.begin(), resources.skyboxImage.end())))) << '\n';
    if (hasTerrain) {
        file << "grass_settings " << resources.grassHeightScale << " \"\"\n"
             << "grass_growth " << resources.grassGrowth.minimumTilt << ' '
             << resources.grassGrowth.maximumTilt << ' ' << resources.grassGrowth.noiseSize << '\n'
             << "grass_blade_width " << resources.grassGrowth.minimumBladeWidth << ' '
             << resources.grassGrowth.maximumBladeWidth << '\n';
        if (resources.terrainDetails) file << "terrain_details 1\n";
        if (resources.terrainMeadowShading) file << "terrain_meadow_shading 1\n";
        if (!hasRoadMesh) {
            file << "terrain_road_ochre_ratio " << resources.savedOchreDirtRatio << '\n';
            resources.savedRoadPaint.writeStrokes(file);
        }
        if (!resources.roadLayoutPath.empty()) {
            file << "terrain_road_layout " << std::quoted(reference(resources.roadLayoutPath)) << '\n';
        }
        for (std::size_t i = 0; i < resources.savedRoadPaths.size(); ++i) {
            const auto& path = resources.savedRoadPaths[i];
            file << "terrain_road_path " << path.width << ' ' << path.points.size();
            for (const auto& point : path.points) file << ' ' << point.x << ' ' << point.y;
            file << '\n';
        }
    }
    if (!resources.terrainPath.empty()) {
        file << "terrain_resource " << std::quoted(reference(resources.terrainPath)) << "\n"
             << "player_present " << (resources.sceneHasPlayer ? 1 : 0) << "\n";
        if (resources.sceneClickToMove) file << "player_click_to_move 1\n";
        if (resources.sceneHasPlayer) {
            file << "player_move_speed_multiplier " << resources.playerMoveSpeedMultiplier << '\n';
            if (const auto distance = resources.playerCameraFollowDistance) {
                file << "player_camera_follow_distance " << *distance << '\n';
            }
            if (const auto height = resources.playerCameraHeight) {
                file << "player_camera_height " << *height << '\n';
            }
        }
        if (resources.playerSpawnPosition.has_value()) {
            file << "player_spawn_position " << resources.playerSpawnPosition->x << ' '
                 << resources.playerSpawnPosition->y << ' ' << resources.playerSpawnPosition->z << "\n";
        }
        if (resources.sceneHasPlayer && !resources.playerModelPath.empty()) {
            file << "player_model_resource "
                 << std::quoted(reference(resources.playerModelPath)) << "\n";
        }
        if (!resources.waterPath.empty()) {
            file << "water_resource " << std::quoted(reference(resources.waterPath))
                 << "\n";
        }
    }
    if (!resources.mushroomModelPath.empty()) {
        file << "mushroom_model_resource "
             << std::quoted(reference(resources.mushroomModelPath)) << "\n";
    }
    if (resources.forestPatch) {
        const auto& patch = *resources.forestPatch;
        file << "forest_patch " << patch.seed << ' ' << patch.treeCount << ' '
             << patch.nearDistance << ' ' << patch.farDistance;
        if (patch.lodSplit) {
            file << ' ' << patch.lodSplit->lod0Count << ' ' << patch.lodSplit->splitDistance;
        }
        file << '\n';
        for (const auto& species : resources.forestSpecies) {
            file << "forest_species " << std::quoted(reference(species.model)) << ' '
                 << std::quoted(species.group) << ' ' << species.minimumScale << ' '
                 << species.maximumScale << ' ' << species.weight << '\n';
        }
    }
    for (const SceneModelResource& model : document.models) {
        if (model.playerModel) {
            continue;
        }
        file << "model_resource_path "
             << std::quoted(reference(model.path))
             << ' ' << model.rootNodeId << "\n";
        if (const auto entry = resources.savedPatrols.find(model.rootNodeId); entry != resources.savedPatrols.end()) {
            const auto& patrol = entry->second;
            file << (patrol.plantsMushrooms ? "node_spore_patrol " : "node_patrol ") << model.rootNodeId << ' ' << patrol.enabled << ' '
                 << patrol.offset.x << ' ' << patrol.offset.y << ' ' << patrol.speed << ' '
                 << patrol.wait << ' ' << patrol.facingOffsetDegrees << ' '
                 << std::quoted(patrol.walkClip) << ' ' << std::quoted(patrol.idleClip) << '\n';
        }
    }
    for (const auto& a : document.attachments) {
        const auto& t = a.translation;
        const auto& r = a.rotationDegrees;
        file << "node_attachment " << a.owner << ' ' << std::quoted(a.bone) << ' ' << a.model << ' '
             << a.equipped << ' ' << t.x << ' ' << t.y << ' ' << t.z << ' '
             << r.x << ' ' << r.y << ' ' << r.z << ' ' << a.scale << '\n';
    }
    for (const auto& animation : document.mesh.skeletalAnimationInstances) {
        if (!animation.settingsEdited || animation.activeClip >= animation.animationCount) continue;
        const auto& clip = document.mesh.skeletalAnimations[animation.animationStart + animation.activeClip];
        file << "node_skeletal " << animation.ownerNodeId << ' ' << animation.activeClip << ' '
             << std::quoted(clip.name) << ' ' << animation.enabled << ' ' << animation.looping << ' '
             << animation.playing << ' ' << animation.playbackSpeed << '\n';
    }
    if (settings.hdr.enabled) {
        const auto& h = settings.hdr;
        file << "hdr_composition " << h.bloomLevels << ' ' << h.bloomThreshold << ' '
             << h.bloomSmoothing << ' ' << h.bloomIntensity << ' ' << h.bloomRadius << ' '
             << h.exposure << ' ' << h.smaa << ' ' << h.clearColor.r << ' '
             << h.clearColor.g << ' ' << h.clearColor.b;
        if (h.toneMap) file << ' ' << 1;
        file << "\n";
    }
    if (settings.fog.enabled) {
        const auto& fog = settings.fog;
        file << "distance_fog " << fog.startDistance << ' ' << fog.halfDistance << ' '
             << fog.maxOpacity << ' ' << fog.horizonColor.r << ' ' << fog.horizonColor.g << ' '
             << fog.horizonColor.b << ' ' << fog.upperColor.r << ' ' << fog.upperColor.g << ' '
             << fog.upperColor.b << "\n";
    }
    const auto& env = settings.fog.environment;
    if (env.enabled) {
        file << "environment_fog " << env.startDistance << ' ' << env.endDistance << ' ' << env.opacity << ' '
             << env.color.r << ' ' << env.color.g << ' ' << env.color.b << ' '
             << env.baseHeight << ' ' << env.topHeight << ' ' << env.heightOpacity << ' '
             << env.heightColor.r << ' ' << env.heightColor.g << ' ' << env.heightColor.b << '\n';
    }
    if (settings.fog.floatingMistOpacity > 0.0f) {
        file << "floating_mist " << settings.fog.floatingMistOpacity << '\n';
    }
    const auto& view = settings.authored;
    if (view.enabled) {
        file << "authored_view " << view.target.x << ' ' << view.target.y << ' ' << view.target.z << ' '
             << view.up.x << ' ' << view.up.y << ' ' << view.up.z << ' ' << view.fov << ' ' << view.minimumAspect << "\n";
    }
    if (view.orbitEnabled) {
        file << "camera_orbit " << view.orbitPitchLimits.x << ' ' << view.orbitPitchLimits.y << "\n";
    }
    if (settings.transition.enabled) {
        const auto& t = settings.transition;
        file << "material_transition " << t.delay << ' ' << t.duration << ' ' << t.dwell << ' '
             << t.autoplay << ' ' << t.activeFov << ' ' << t.distanceOffset << "\n";
    }
    if (settings.effectCamera) {
        const auto& framing = *settings.effectCamera;
        file << "effect_camera " << settings.effectCameraTarget.x << ' ' << settings.effectCameraTarget.y << ' ' << settings.effectCameraTarget.z << ' '
             << framing.up.x << ' ' << framing.up.y << ' ' << framing.up.z << ' '
             << framing.fov << ' ' << framing.aspect << '\n';
    }
    file << "sun_present " << (resources.sceneHasSun ? 1 : 0) << "\n"
         << "camera_position " << settings.cameraPosition.x << ' '
         << settings.cameraPosition.y << ' ' << settings.cameraPosition.z << "\n"
         << "ambient_color " << settings.ambientLightColor.r << ' '
         << settings.ambientLightColor.g << ' ' << settings.ambientLightColor.b << "\n"
         << "ambient_intensity " << settings.ambientLightIntensity << "\n"
         << "sun_light_direction " << settings.sunLightDirection.x << ' '
         << settings.sunLightDirection.y << ' ' << settings.sunLightDirection.z << "\n"
         << "sun_light_color " << settings.sunLightColor.r << ' '
         << settings.sunLightColor.g << ' ' << settings.sunLightColor.b << "\n"
         << "sun_light_intensity " << settings.sunLightIntensity << "\n"
         << "shader_demo " << settings.postProcessEffect << ' '
         << settings.postProcessStrength << ' ' << settings.postProcessParameter << ' '
         << settings.postProcessSplitPosition << ' ' << (settings.postProcessSplitView ? 1 : 0) << "\n";
    for (const std::uint32_t nodeId : document.removed) {
        file << "node_removed " << nodeId << "\n";
    }
    for (const auto& particle : settings.pendingParticleSystems) {
        saveParticleSystemSettings(file, particle.nodeId, target, particle.settings);
    }
    for (const auto& effect : settings.pendingRealtimeEffects) {
        file << "realtime_effect " << effect.id << ' ' << std::quoted(effect.path)
             << ' ' << effect.autoPlay << ' ' << effect.loop;
        if (effect.skillIndex) {
            const auto& skill = effect.skill;
            file << " skill " << kPlayerSkillKeys.at(*effect.skillIndex) << ' ' << skill.forwardOffset
                 << ' ' << skill.heightOffset << ' ' << skill.followPlayer;
            if (skill.travelSpeed > 0.0f) file << " travel " << skill.travelSpeed << ' ' << skill.travelDelay;
        }
        file << '\n';
    }
    saveNodeTransformSettings(file, document.mesh.hierarchy);
    for (const ModelNode& node : document.mesh.additionalNodes) {
        saveNodeTransformSettings(file, node);
    }
    saveNodeRenderSettings(file, document.mesh.hierarchy);
    for (const ModelNode& node : document.mesh.additionalNodes) {
        saveNodeRenderSettings(file, node);
    }
    saveNodeAnimationSettings(file, document.mesh.hierarchy);
    for (const ModelNode& node : document.mesh.additionalNodes) {
        saveNodeAnimationSettings(file, node);
    }
    saveUserMaterials(file, target, document.mesh.materials, materialIndices);
    for (std::size_t index = 0; index < document.mesh.materials.size(); ++index) {
        const auto remap = materialIndices.find(index);
        if (remap == materialIndices.end()) continue;
        const auto& m = document.mesh.materials[index];
        if (!m.drawBackFacesFirst && !m.depthLessEqual && !m.samplesOpaqueScene &&
            !m.transitionOpacity && !m.customParameters) continue;
        const auto& a = m.shaderParameters0;
        const auto& b = m.shaderParameters1;
        file << "material_effect " << remap->second << ' ' << m.drawBackFacesFirst << ' '
             << m.depthLessEqual << ' ' << m.samplesOpaqueScene << ' ' << m.transitionOpacity << ' '
             << m.transitionVisibleFrom << ' ' << m.transitionVisibleUntil << ' ' << m.customParameters << ' '
             << a.x << ' ' << a.y << ' ' << a.z << ' ' << a.w << ' '
             << b.x << ' ' << b.y << ' ' << b.z << ' ' << b.w << "\n";
    }
    saveNodeMaterialSettings(file, document.mesh.hierarchy, materialIndices);
    for (const ModelNode& node : document.mesh.additionalNodes) {
        saveNodeMaterialSettings(file, node, materialIndices);
    }
    for (const auto& record : document.extraRecords) file << record << '\n';
}

void SceneSnapshot::save(const std::filesystem::path& target) const {
    namespace fs = std::filesystem;
    const auto suffix = ".tmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    auto staged = target;
    staged += suffix;
    const auto layout = target.parent_path() / placementName(target);
    const auto collisions = target.parent_path() / collisionName(target);
    auto stagedCollisions = collisions;
    stagedCollisions += suffix;
    auto oldCollisions = stagedCollisions;
    oldCollisions += ".bak";
    bool savedCollisions = false;
    bool publishedCollisions = false;
    auto backup = layout;
    backup += suffix;
    bool backedUp = false;
    bool published = false;
    std::error_code ignored;
    try {
        std::ofstream file(staged);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        write(file, target);
        file.close();

        if (!document.models.empty()) {
            writeColliders(*this, stagedCollisions);
            if (fs::exists(collisions)) savedCollisions = fs::copy_file(collisions, oldCollisions);
            fs::rename(stagedCollisions, collisions);
            publishedCollisions = true;
        }
        // Validate the scene and its collision reference before committing the scene.
        const auto parsed = SceneSource::read(staged);
        if (!parsed.settingsValid) throw std::runtime_error("Invalid staged scene");
        if (!placements.empty()) {
            if (fs::exists(layout)) backedUp = fs::copy_file(layout, backup);
            saveScenePlacements(layout, placements);
            published = true;
        }
        fs::rename(staged, target);
    } catch (...) {
        fs::remove(staged, ignored);
        fs::remove(stagedCollisions, ignored);
        if (publishedCollisions) {
            if (savedCollisions) fs::rename(oldCollisions, collisions);
            else fs::remove(collisions);
        } else if (savedCollisions) fs::remove(oldCollisions, ignored);
        if (published) {
            // Leave the backup in place if rollback itself fails.
            if (backedUp) fs::rename(backup, layout);
            else fs::remove(layout);
        } else if (backedUp) {
            fs::remove(backup, ignored);
        }
        throw;
    }
    if (backedUp) fs::remove(backup, ignored);
    if (savedCollisions) fs::remove(oldCollisions, ignored);
}

} // namespace VulkCore
