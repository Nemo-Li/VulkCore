#include "vulkcore/Scene/SceneSerializer.hpp"
#include "vulkcore/Terrain/MeadowTrees.hpp"

#include "ColliderYaml.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace VulkCore {
namespace {

std::string shaderConfigToken(const std::string& token) {
    return token == "-" ? std::string{} : token;
}

bool isForestArchive(const std::filesystem::path& path) {
    auto ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".sbfres" || ext == ".bfres";
}

} // namespace

SceneSource SceneSource::read(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("Scene file could not be opened: " + path.string());
    SceneSource resources;
    resources.parse(input, path);
    if (!resources.collisionPath.empty()) {
        const auto file = resolveScenePath(path, resources.collisionPath);
        const auto data = collider_yaml::load(file);
        for (const auto& entry : data) {
            const auto id = entry.first.as<std::uint32_t>();
            if (!id || resources.staticColliders.contains(id) || resources.characterCapsules.contains(id) ||
                std::find(resources.gravityNodeIds.begin(), resources.gravityNodeIds.end(), id) != resources.gravityNodeIds.end())
                throw std::runtime_error("Invalid or duplicate collider node " + std::to_string(id));
            const auto config = collider_yaml::parse(entry.second);
            if (config.type == ColliderType::Character) resources.characterCapsules.emplace(id, config.capsule);
            else if (config.type == ColliderType::GravityBox) resources.gravityNodeIds.push_back(id);
            else if (config.type != ColliderType::None) resources.staticColliders.emplace(id, config.type);
        }
    }
    if (input.bad()) throw std::runtime_error("Failed to read scene: " + path.string());
    return resources;
}

void SceneSource::parse(std::istream& input, const std::filesystem::path& configPath) {
    std::unordered_set<std::uint32_t> roots;
    std::string line;
    std::size_t lineNumber = 0;
    const auto invalid = [&](const char* message) {
        return std::runtime_error(std::string(message) + " (line " + std::to_string(lineNumber) + ")");
    };
    while (std::getline(input, line)) {
        ++lineNumber;
        std::istringstream sceneFile(line);
        std::string key;
        if (!(sceneFile >> key)) continue;
        if (key == "node_capsule") {
            std::uint32_t id = 0;
            CharacterCapsule capsule;
            if (!(sceneFile >> id >> capsule.height >> capsule.radius) || !id ||
                !std::isfinite(capsule.height) || !std::isfinite(capsule.radius) ||
                capsule.radius <= 0 || capsule.height < 2 * capsule.radius) {
                throw invalid("Scene file has invalid character capsule dimensions.");
            }
            characterCapsules.insert_or_assign(id, capsule);
        } else if (key == "node_attachment") {
            BoneAttachment a;
            auto& t = a.translation;
            auto& r = a.rotationDegrees;
            if (!(sceneFile >> a.owner >> std::quoted(a.bone) >> a.model >> a.equipped
                  >> t.x >> t.y >> t.z >> r.x >> r.y >> r.z >> a.scale) ||
                !a.owner || !a.model || (a.model - 1) % kSceneModelNodeStride != 0 ||
                a.owner == a.model || a.bone.empty() || a.scale <= 0 ||
                !std::isfinite(a.scale) || !std::isfinite(t.x) || !std::isfinite(t.y) || !std::isfinite(t.z) ||
                !std::isfinite(r.x) || !std::isfinite(r.y) || !std::isfinite(r.z)) {
                throw invalid("Invalid bone attachment.");
            }
            for (const auto& other : attachments) {
                if (other.model == a.model || other.owner == a.model || other.model == a.owner ||
                    (a.equipped && other.equipped && a.owner == other.owner && a.bone == other.bone)) {
                    throw invalid("Conflicting bone attachments.");
                }
            }
            attachments.push_back(std::move(a));
        } else if (key == "node_patrol" || key == "node_spore_patrol") {
            std::uint32_t id = 0;
            int enabled = 0;
            EnemyPatrol patrol;
            if (!(sceneFile >> id >> enabled >> patrol.offset.x >> patrol.offset.y >> patrol.speed >>
                  patrol.wait >> patrol.facingOffsetDegrees >> std::quoted(patrol.walkClip) >> std::quoted(patrol.idleClip)) ||
                !std::isfinite(patrol.offset.x) || !std::isfinite(patrol.offset.y) ||
                !std::isfinite(patrol.speed) || !std::isfinite(patrol.wait) || !std::isfinite(patrol.facingOffsetDegrees)) {
                throw invalid("Scene file has invalid patrol settings.");
            }
            patrol.plantsMushrooms = key == "node_spore_patrol";
            patrol.enabled = enabled != 0;
            patrol.offset = glm::clamp(patrol.offset, glm::vec2(-500.0f), glm::vec2(500.0f));
            patrol.speed = std::clamp(patrol.speed, 0.1f, 20.0f);
            patrol.wait = std::clamp(patrol.wait, 0.0f, 30.0f);
            patrol.facingOffsetDegrees = std::clamp(patrol.facingOffsetDegrees, -180.0f, 180.0f);
            savedPatrols.insert_or_assign(id, std::move(patrol));
        } else if (key == "node_skeletal") {
            std::uint32_t id = 0;
            SavedAnimation animation;
            if (!(sceneFile >> id >> animation.clipIndex >> std::quoted(animation.clipName) >>
                  animation.enabled >> animation.looping >> animation.playing >> animation.speed) ||
                !std::isfinite(animation.speed)) {
                throw invalid("Scene file has invalid skeletal playback settings.");
            }
            savedAnimations.insert_or_assign(id, std::move(animation));
        } else if (key == "node_gravity") {
            std::uint32_t id = 0;
            if (!(sceneFile >> id)) {
                throw invalid("Scene file has an invalid gravity node ID.");
            }
            gravityNodeIds.push_back(id);
        } else if (key == "model_resource_path") {
            std::string configuredPath;
            if (!(sceneFile >> std::quoted(configuredPath))) {
                throw invalid("Scene file has an invalid model path.");
            }
            auto& suffixStream = sceneFile;
            std::uint64_t savedRootNodeId = 0;
            std::optional<std::uint32_t> rootNodeId;
            if (suffixStream >> savedRootNodeId) {
                if (savedRootNodeId == 0 ||
                    savedRootNodeId > std::numeric_limits<std::uint32_t>::max() ||
                    (savedRootNodeId - 1) % kSceneModelNodeStride != 0) {
                    throw invalid("Scene file has an invalid model root node ID.");
                }
                rootNodeId = static_cast<std::uint32_t>(savedRootNodeId);
                if (!roots.insert(*rootNodeId).second) throw invalid("Duplicate model root node ID.");
            }
            modelReferences.push_back({std::filesystem::path(std::u8string(configuredPath.begin(), configuredPath.end())), rootNodeId});
        } else if (key == "forest_patch") {
            std::string record;
            std::getline(sceneFile, record);
            if (const auto comment = record.find('#'); comment != std::string::npos) record.resize(comment);
            std::istringstream forest(record);
            ForestPatch patch;
            if (forestPatch || !(forest >> patch.seed >> patch.treeCount >> patch.nearDistance >> patch.farDistance) ||
                patch.treeCount == 0 || patch.treeCount > 4096 ||
                !(patch.nearDistance >= 8.0f && patch.nearDistance < patch.farDistance && patch.farDistance <= 4000.0f)) {
                throw invalid("Scene file has invalid forest patch settings.");
            }
            if (!(forest >> std::ws).eof()) {
                ForestPatch::LodSplit split;
                if (!(forest >> split.lod0Count >> split.splitDistance) || !(forest >> std::ws).eof() ||
                    split.lod0Count > patch.treeCount ||
                    !(split.splitDistance > patch.nearDistance && split.splitDistance < patch.farDistance)) {
                    throw invalid("Scene file has an invalid forest LOD split.");
                }
                patch.lodSplit = split;
            }
            forestPatch = patch;
        } else if (key == "forest_species") {
            ForestSpecies species;
            std::string configuredPath;
            if (forestSpecies.size() >= 12 || !(sceneFile >> std::quoted(configuredPath) >> std::quoted(species.group) >>
                species.minimumScale >> species.maximumScale >> species.weight) ||
                configuredPath.empty() || species.group.empty() ||
                !(isForestArchive(configuredPath) ||
                    (MeadowTrees::isRecipe(configuredPath) && MeadowTrees::groupIndex(species.group))) ||
                !(species.minimumScale >= 0.1f && species.maximumScale >= species.minimumScale &&
                    species.maximumScale <= 4.0f && species.weight > 0.0f && species.weight <= 100.0f)) {
                throw invalid("Scene file has an invalid forest species.");
            }
            species.model = std::filesystem::path(std::u8string(configuredPath.begin(), configuredPath.end()));
            forestSpecies.push_back(std::move(species));
        } else if (key == "terrain_resource") {
            std::string configuredPath;
            if (!(sceneFile >> std::quoted(configuredPath))) {
                throw invalid("Scene file has an invalid terrain path.");
            }
            terrainPath = std::filesystem::path(std::u8string(configuredPath.begin(), configuredPath.end()));
        } else if (key == "scene_placements" || key == "scene_collisions") {
            auto& sidecar = key == "scene_placements" ? placementLayoutPath : collisionPath;
            auto& data = sceneFile;
            std::string configuredPath, extra;
            if (!sidecar.empty() || !(data >> std::quoted(configuredPath)) ||
                configuredPath.empty() || data >> extra) {
                throw invalid("Scene file has an invalid sidecar reference.");
            }
            sidecar = std::filesystem::path(std::u8string(configuredPath.begin(), configuredPath.end()));
        } else if (key == "terrain_road_layout") {
            auto& data = sceneFile;
            std::string configuredPath, extra;
            if (!roadLayoutPath.empty() || !(data >> std::quoted(configuredPath)) ||
                configuredPath.empty() || data >> extra) {
                throw invalid("Scene file has an invalid terrain road layout reference.");
            }
            roadLayoutPath = std::filesystem::path(std::u8string(configuredPath.begin(), configuredPath.end()));
        } else if (key == "terrain_road_path") {
            TerrainRoadPath path;
            std::size_t count = 0;
            auto& data = sceneFile;
            bool valid = (data >> path.width >> count) && std::isfinite(path.width) &&
                path.width >= 0.5f && path.width <= 24.0f &&
                count >= 2 && count <= 256 && savedRoadPaths.size() < 64;
            float length = 0.0f;
            for (std::size_t i = 0; valid && i < count; ++i) {
                glm::vec2 point{};
                valid = (data >> point.x >> point.y) && std::isfinite(point.x) &&
                    std::isfinite(point.y) && std::abs(point.x) <= 10000.0f && std::abs(point.y) <= 10000.0f;
                if (valid && !path.points.empty()) {
                    const float span = glm::length(point - path.points.back());
                    length += span;
                    valid = span >= 0.05f && length <= 2000.0f;
                }
                if (valid) path.points.push_back(point);
            }
            std::string extra;
            if (!valid || data >> extra) {
                throw invalid("Scene file has an invalid terrain road path.");
            }
            savedRoadPaths.push_back(std::move(path));
        } else if (key == "terrain_road") {
            if (!savedRoadPaint.readStroke(sceneFile)) {
                throw invalid("Scene file has an invalid terrain road stroke.");
            }
        } else if (key == "terrain_road_ochre_ratio") {
            if (!(sceneFile >> savedOchreDirtRatio) || !std::isfinite(savedOchreDirtRatio) ||
                savedOchreDirtRatio < 0.0f || savedOchreDirtRatio > 1.0f) {
                throw invalid("Scene file has an invalid ochre dirt ratio.");
            }
        } else if (key == "water_resource") {
            std::string configuredPath;
            if (!(sceneFile >> std::quoted(configuredPath))) {
                throw invalid("Scene file has an invalid water path.");
            }
            waterPath = std::filesystem::path(std::u8string(configuredPath.begin(), configuredPath.end()));
        } else if (key == "player_model_resource") {
            std::string configuredPath;
            if (!(sceneFile >> std::quoted(configuredPath)) || configuredPath.empty()) {
                throw invalid("Scene file has an invalid player model path.");
            }
            playerModelPath = std::filesystem::path(std::u8string(configuredPath.begin(), configuredPath.end()));
        } else if (key == "mushroom_model_resource") {
            std::string configuredPath;
            if (!(sceneFile >> std::quoted(configuredPath)) || configuredPath.empty()) {
                throw invalid("Scene file has an invalid mushroom model path.");
            }
            mushroomModelPath = std::filesystem::path(std::u8string(configuredPath.begin(), configuredPath.end()));
        } else if (key == "player_present") {
            int present = 1;
            if (!(sceneFile >> present) || (present != 0 && present != 1)) {
                throw invalid("Scene file has an invalid player state.");
            }
            sceneHasPlayer = present != 0;
        } else if (key == "player_click_to_move") {
            int enabled = 0;
            if (!(sceneFile >> enabled) || (enabled != 0 && enabled != 1)) {
                throw invalid("Scene file has an invalid player movement setting.");
            }
            sceneClickToMove = enabled != 0;
        } else if (key == "player_move_speed_multiplier") {
            if (!(sceneFile >> playerMoveSpeedMultiplier) || !std::isfinite(playerMoveSpeedMultiplier) ||
                playerMoveSpeedMultiplier < PlayerSettings::kMinMoveSpeedMultiplier ||
                playerMoveSpeedMultiplier > PlayerSettings::kMaxMoveSpeedMultiplier) {
                throw invalid("Scene file has an invalid player move speed multiplier.");
            }
        } else if (key == "player_camera_follow_distance") {
            float distance = 0.0f;
            if (!(sceneFile >> distance) || !std::isfinite(distance) ||
                distance < PlayerSettings::kMinCameraFollowDistance ||
                distance > PlayerSettings::kMaxCameraFollowDistance) {
                throw invalid("Scene file has an invalid player camera follow distance.");
            }
            playerCameraFollowDistance = distance;
        } else if (key == "player_camera_height") {
            float height = 0.0f;
            if (!(sceneFile >> height) || !std::isfinite(height) ||
                height < PlayerSettings::kMinCameraHeight || height > PlayerSettings::kMaxCameraHeight) {
                throw invalid("Scene file has an invalid player camera height.");
            }
            playerCameraHeight = height;
        } else if (key == "player_spawn_position") {
            glm::vec3 configuredPosition(0.0f);
            if (!(sceneFile >> configuredPosition.x >> configuredPosition.y >> configuredPosition.z) ||
                !std::isfinite(configuredPosition.x) ||
                !std::isfinite(configuredPosition.y) ||
                !std::isfinite(configuredPosition.z)) {
                throw invalid("Scene file has an invalid player spawn position.");
            }
            playerSpawnPosition = configuredPosition;
        } else if (key == "skybox") {
            int enabled = 0;
            if (!(sceneFile >> enabled >> std::quoted(skyboxImage)) ||
                (enabled != 0 && enabled != 1)) {
                throw invalid("Scene file has invalid skybox settings.");
            }
            sceneHasSkybox = enabled != 0;
        } else if (key == "grass_settings") {
            std::string legacyGroundImage;
            if (!(sceneFile >> grassHeightScale >> std::quoted(legacyGroundImage)) ||
                !std::isfinite(grassHeightScale) || grassHeightScale < 0.25f ||
                grassHeightScale > 3.0f) {
                throw invalid("Scene file has invalid grass settings.");
            }
        } else if (key == "terrain_details") {
            int enabled = 0;
            if (!(sceneFile >> enabled) || (enabled != 0 && enabled != 1)) {
                throw invalid("Scene file has invalid terrain detail settings.");
            }
            terrainDetails = enabled != 0;
        } else if (key == "terrain_meadow_shading") {
            int enabled;
            if (!(sceneFile >> enabled) || (enabled != 0 && enabled != 1)) {
                throw invalid("Scene file has invalid meadow shading settings.");
            }
            terrainMeadowShading = enabled != 0;
        } else if (key == "grass_growth") {
            if (!(sceneFile >> grassGrowth.minimumTilt >> grassGrowth.maximumTilt >> grassGrowth.noiseSize) ||
                !std::isfinite(grassGrowth.minimumTilt) || !std::isfinite(grassGrowth.maximumTilt) ||
                !std::isfinite(grassGrowth.noiseSize) || grassGrowth.minimumTilt < 0.0f ||
                grassGrowth.maximumTilt > GrassGrowthSettings::kMaxTilt ||
                grassGrowth.minimumTilt > grassGrowth.maximumTilt ||
                grassGrowth.noiseSize < GrassGrowthSettings::kMinNoiseSize ||
                grassGrowth.noiseSize > GrassGrowthSettings::kMaxNoiseSize) {
                throw invalid("Scene file has invalid grass growth settings.");
            }
        } else if (key == "grass_blade_width") {
            if (!(sceneFile >> grassGrowth.minimumBladeWidth >> grassGrowth.maximumBladeWidth) ||
                !std::isfinite(grassGrowth.minimumBladeWidth) || !std::isfinite(grassGrowth.maximumBladeWidth) ||
                grassGrowth.minimumBladeWidth < GrassGrowthSettings::kMinBladeWidth ||
                grassGrowth.maximumBladeWidth > GrassGrowthSettings::kMaxBladeWidth ||
                grassGrowth.minimumBladeWidth > grassGrowth.maximumBladeWidth) {
                throw invalid("Scene file has invalid grass blade widths.");
            }
        } else if (key == "sun_present") {
            int present = 0;
            if (!(sceneFile >> present) || (present != 0 && present != 1)) {
                throw invalid("Scene file has an invalid sun state.");
            }
            sceneHasSun = present != 0;
        } else {
            settingsValid = settingsValid && settings.parseRecord(key, sceneFile, line, configPath);
        }
    }

    settingsValid = settingsValid && settings.finite();

    // Ignore old unnumbered model references from the standalone VFX preview.
    // Saved editor instances have stable root IDs and still belong to the scene.
    if (configPath.filename() == "tornado.scene") {
        std::erase_if(modelReferences, [](const auto& model) { return !model.rootNodeId; });
        terrainPath.clear();
        roadLayoutPath.clear();
        waterPath.clear();
        playerModelPath.clear();
        mushroomModelPath.clear();
        playerSpawnPosition.reset();
        sceneHasPlayer = false;
        sceneHasSun = false;
    }
}

bool SceneSettings::parseRecord(const std::string& key, std::istream& file, const std::string& record,
                                const std::filesystem::path& configPath) {
    const auto resolveResourcePath = [&configPath](const std::string& value) {
        return resolveScenePath(configPath, std::u8string(value.begin(), value.end()));
    };
    const auto validFogColor = [](const glm::vec3& color) {
        return glm::all(glm::greaterThanEqual(color, glm::vec3(0.0f))) &&
            glm::all(glm::lessThanEqual(color, glm::vec3(1.0f)));
    };
    if (key == "position") {
        if (!(file >> legacyTranslation.x >> legacyTranslation.y >> legacyTranslation.z)) {
            return false;
        }
        hasLegacyTransformSettings = true;
    } else if (key == "rotation_degrees") {
        if (!(file >> legacyRotationDegrees.x >> legacyRotationDegrees.y >>
              legacyRotationDegrees.z)) {
            return false;
        }
        hasLegacyTransformSettings = true;
    } else if (key == "scale") {
        if (!(file >> legacyScaleFactor)) {
            return false;
        }
        hasLegacyTransformSettings = true;
    } else if (key == "node_transform") {
        PendingNodeTransform transform;
        if (!(file >> transform.nodeId >> transform.translation.x >>
              transform.translation.y >> transform.translation.z >>
              transform.rotationDegrees.x >> transform.rotationDegrees.y >>
              transform.rotationDegrees.z >> transform.scaleFactor) ||
            transform.scaleFactor <= 0.0f) {
            return false;
        }
        pendingNodeTransforms.push_back(transform);
    } else if (key == "node_render") {
        PendingNodeRender render;
        int enabled = 1;
        if (!(file >> render.nodeId >> enabled) || (enabled != 0 && enabled != 1)) {
            return false;
        }
        render.enabled = enabled != 0;
        pendingNodeRenderSettings.push_back(render);
    } else if (key == "node_removed") {
        PendingRemovedNode removed;
        if (!(file >> removed.nodeId)) {
            return false;
        }
        pendingRemovedNodes.push_back(removed);
    } else if (key == "node_animation") {
        PendingNodeAnimation animation;
        int enabled = 0;
        if (!(file >> animation.nodeId >> enabled >>
              animation.initialDegrees.x >> animation.initialDegrees.y >>
              animation.initialDegrees.z >> animation.speedDegrees.x >>
              animation.speedDegrees.y >> animation.speedDegrees.z)) {
            return false;
        }
        if (enabled != 0 && enabled != 1) {
            return false;
        }
        animation.enabled = enabled != 0;
        pendingNodeAnimations.push_back(animation);
    } else if (key == "node_shaders") {
        PendingNodeShaders shaders;
        if (!(file >> shaders.nodeId)) {
            return false;
        }
        for (std::string& shaderName : shaders.configuration.shaderNames) {
            std::string token;
            if (!(file >> token)) {
                return false;
            }
            shaderName = shaderConfigToken(token);
        }
        pendingNodeShaders.push_back(std::move(shaders));
    } else if (key == "node_water") {
        PendingNodeWater water;
        if (!(file >> water.nodeId >> water.settings.flowDirection.x >>
              water.settings.flowDirection.y >> water.settings.flowSpeed >>
              water.settings.flowStrength >> water.settings.flowTurbulence >>
              water.settings.waveScale >> water.settings.waveHeight)) {
            return false;
        }
        pendingNodeWater.push_back(water);
    } else if (key == "material") {
        PendingMaterial pending;
        int blendMode = 0;
        int depthWrite = 1;
        int doubleSided = 0;
        std::string texturePath;
        auto& materialStream = file;
        if (!(materialStream >> pending.materialIndex >>
              std::quoted(pending.material.name) >>
              pending.material.baseColor.r >> pending.material.baseColor.g >>
              pending.material.baseColor.b >> pending.material.baseColor.a >>
              pending.material.metallic >> pending.material.roughness >>
              pending.material.opacity >> blendMode >> depthWrite >> doubleSided >>
              std::quoted(texturePath))) {
            return false;
        }
        if (blendMode < 0 || blendMode > 3 ||
            (depthWrite != 0 && depthWrite != 1) ||
            (doubleSided != 0 && doubleSided != 1)) {
            return false;
        }
        pending.material.blendMode = static_cast<MaterialData::BlendMode>(blendMode);
        pending.material.depthWrite = depthWrite != 0;
        pending.material.doubleSided = doubleSided != 0;
        pending.keepEmbeddedBaseColor = texturePath == "@embedded";
        if (!pending.keepEmbeddedBaseColor) {
            pending.material.texturePath = resolveResourcePath(texturePath);
        }
        pending.material.userCreated = true;
        // Material lines written by the first Material implementation did
        // not contain shader/water fields. Keep those materials valid and
        // use default shader/water settings when the optional suffix is
        // absent.
        std::string firstOptionalToken;
        if (materialStream >> firstOptionalToken) {
            pending.material.shaderConfiguration.shader(ShaderStage::Vertex) =
                shaderConfigToken(firstOptionalToken);
            for (std::size_t stageIndex = 1; stageIndex < kShaderStageCount; ++stageIndex) {
                std::string token;
                if (!(materialStream >> token)) {
                    return false;
                }
                pending.material.shaderConfiguration.shader(
                    static_cast<ShaderStage>(stageIndex)
                ) = shaderConfigToken(token);
            }
            if (!(materialStream >> pending.material.waterShaderSettings.flowDirection.x >>
                            pending.material.waterShaderSettings.flowDirection.y >>
                            pending.material.waterShaderSettings.flowSpeed >>
                            pending.material.waterShaderSettings.flowStrength >>
                            pending.material.waterShaderSettings.flowTurbulence >>
                            pending.material.waterShaderSettings.waveScale >>
                            pending.material.waterShaderSettings.waveHeight)) {
                return false;
            }
            // Emission was added after the original material settings.
            // Keep older config files valid when this optional suffix is
            // absent.
            if (materialStream >> pending.material.emissionColor.r) {
                if (!(materialStream >> pending.material.emissionColor.g >>
                      pending.material.emissionColor.b >>
                      pending.material.emissionStrength)) {
                    return false;
                }
            }
        }
        pendingMaterials.push_back(std::move(pending));
    } else if (key == "hdr_composition") {
        auto& hdrStream = file;
        int smaa = 0;
        if (!(hdrStream >> hdr.bloomLevels >> hdr.bloomThreshold >> hdr.bloomSmoothing >>
                           hdr.bloomIntensity >> hdr.bloomRadius >> hdr.exposure >> smaa >>
                           hdr.clearColor.r >> hdr.clearColor.g >> hdr.clearColor.b) ||
            hdr.bloomLevels < 0 || hdr.bloomLevels > 8 || hdr.bloomThreshold < 0 ||
            hdr.bloomSmoothing < 0 || hdr.bloomIntensity < 0 || hdr.bloomRadius < 0 ||
            hdr.bloomRadius > 1 || hdr.exposure <= 0 || (smaa != 0 && smaa != 1)) {
            return false;
        }
        hdr.enabled = true;
        hdr.smaa = smaa != 0;
        hdr.toneMap = false;
        int toneMap = 0;
        if (hdrStream >> toneMap) {
            if (toneMap != 0 && toneMap != 1) {
                return false;
            }
            hdr.toneMap = toneMap != 0;
        }
    } else if (key == "distance_fog") {
        if (!(file >> fog.startDistance >> fog.halfDistance >> fog.maxOpacity >>
                     fog.horizonColor.r >> fog.horizonColor.g >> fog.horizonColor.b >>
                     fog.upperColor.r >> fog.upperColor.g >> fog.upperColor.b) ||
            !std::isfinite(fog.startDistance) || fog.startDistance < 0.0f ||
            !std::isfinite(fog.halfDistance) || fog.halfDistance <= 0.0f ||
            !std::isfinite(fog.maxOpacity) || fog.maxOpacity < 0.0f || fog.maxOpacity > 1.0f ||
            !validFogColor(fog.horizonColor) || !validFogColor(fog.upperColor)) {
            return false;
        }
        fog.enabled = true;
    } else if (key == "environment_fog") {
        auto& env = fog.environment;
        if (!(file >> env.startDistance >> env.endDistance >> env.opacity >>
                     env.color.r >> env.color.g >> env.color.b >>
                     env.baseHeight >> env.topHeight >> env.heightOpacity >>
                     env.heightColor.r >> env.heightColor.g >> env.heightColor.b) ||
            !std::isfinite(env.startDistance) || !std::isfinite(env.endDistance) ||
            env.startDistance < 0.0f || env.endDistance <= env.startDistance ||
            !std::isfinite(env.baseHeight) || !std::isfinite(env.topHeight) ||
            env.topHeight <= env.baseHeight || !std::isfinite(env.opacity) ||
            env.opacity < 0.0f || env.opacity > 1.0f || !std::isfinite(env.heightOpacity) ||
            env.heightOpacity < 0.0f || env.heightOpacity > 1.0f ||
            !validFogColor(env.color) || !validFogColor(env.heightColor)) {
            return false;
        }
        env.enabled = true;
    } else if (key == "floating_mist") {
        if (!(file >> fog.floatingMistOpacity) || !std::isfinite(fog.floatingMistOpacity) ||
            fog.floatingMistOpacity < 0.0f || fog.floatingMistOpacity > 1.0f) {
            return false;
        }
    } else if (key == "authored_view") {
        if (!(file >> authored.target.x >> authored.target.y >> authored.target.z >>
                     authored.up.x >> authored.up.y >> authored.up.z >>
                     authored.fov >> authored.minimumAspect) ||
            glm::length(authored.up) < 0.001f || authored.fov <= 0 || authored.fov >= 179 ||
            authored.minimumAspect < 0) {
            return false;
        }
        authored.enabled = true;
        authored.up = glm::normalize(authored.up);
    } else if (key == "effect_camera") {
        EffectCamera framing;
        if (!(file >> effectCameraTarget.x >> effectCameraTarget.y >> effectCameraTarget.z >>
              framing.up.x >> framing.up.y >> framing.up.z >> framing.fov >> framing.aspect) ||
            !std::isfinite(glm::length(effectCameraTarget)) ||
            !std::isfinite(glm::length(framing.up)) || glm::length(framing.up) < 0.001f ||
            framing.fov <= 0.0f || framing.fov >= 179.0f || framing.aspect < 0.01f || framing.aspect > 100.0f) {
            return false;
        }
        framing.up = glm::normalize(framing.up);
        effectCamera = framing;
    } else if (key == "camera_orbit") {
        auto& limits = authored.orbitPitchLimits;
        if (!(file >> limits.x >> limits.y) || !std::isfinite(limits.x) ||
            !std::isfinite(limits.y) || limits.x <= -90.0f ||
            limits.y >= 90.0f || limits.x >= limits.y) {
            return false;
        }
        authored.orbitEnabled = true;
    } else if (key == "material_transition") {
        int autoplay = 0;
        if (!(file >> transition.delay >> transition.duration >> transition.dwell >>
                     autoplay >> transition.activeFov >> transition.distanceOffset) ||
            transition.delay < 0 || transition.duration <= 0 || transition.dwell < 0 ||
            (autoplay != 0 && autoplay != 1) || transition.activeFov < 0 ||
            transition.activeFov >= 179) {
            return false;
        }
        transition.enabled = true;
        transition.autoplay = autoplay != 0;
    } else if (key == "material_effect") {
        MaterialEffect effect{};
        int twoPass = 0, lessEqual = 0, samplesOpaque = 0, hasProgress = 0, custom = 0;
        auto& m = effect.settings;
        if (!(file >> effect.index >> twoPass >> lessEqual >> samplesOpaque >> hasProgress >>
                     m.transitionVisibleFrom >> m.transitionVisibleUntil >> custom >>
                     m.shaderParameters0.x >> m.shaderParameters0.y >> m.shaderParameters0.z >> m.shaderParameters0.w >>
                     m.shaderParameters1.x >> m.shaderParameters1.y >> m.shaderParameters1.z >> m.shaderParameters1.w) ||
            (twoPass & ~1) || (lessEqual & ~1) || (samplesOpaque & ~1) || (hasProgress & ~1) ||
            (custom & ~1) || m.transitionVisibleFrom < 0 || m.transitionVisibleUntil > 1 ||
            m.transitionVisibleFrom > m.transitionVisibleUntil) {
            return false;
        }
        m.drawBackFacesFirst = twoPass != 0;
        m.depthLessEqual = lessEqual != 0;
        m.samplesOpaqueScene = samplesOpaque != 0;
        m.transitionOpacity = hasProgress != 0;
        m.customParameters = custom != 0;
        materialEffects.push_back(std::move(effect));
    } else if (key == "material_textures") {
        PendingMaterialTextures pending;
        std::string normalTexturePath;
        std::string specularTexturePath;
        if (!(file >> pending.materialIndex >> std::quoted(normalTexturePath) >>
              std::quoted(specularTexturePath))) {
            return false;
        }
        pending.normalTexturePath = resolveResourcePath(normalTexturePath);
        pending.specularTexturePath = resolveResourcePath(specularTexturePath);
        pendingMaterialTextures.push_back(std::move(pending));
    } else if (key == "node_material") {
        PendingNodeMaterial material;
        if (!(file >> material.nodeId >> material.materialIndex) ||
            material.materialIndex < -1) {
            return false;
        }
        pendingNodeMaterials.push_back(material);
    } else if (key == "camera_position") {
        present.cameraPosition = true;
        if (!(file >> cameraPosition.x >> cameraPosition.y >> cameraPosition.z)) {
            return false;
        }
    } else if (key == "ambient_color") {
        present.ambientLightColor = true;
        if (!(file >> ambientLightColor.r >> ambientLightColor.g >> ambientLightColor.b)) {
            return false;
        }
    } else if (key == "ambient_intensity") {
        present.ambientLightIntensity = true;
        if (!(file >> ambientLightIntensity)) {
            return false;
        }
    } else if (key == "sun_light_direction") {
        present.sunLightDirection = true;
        if (!(file >> sunLightDirection.x >> sunLightDirection.y >> sunLightDirection.z)) {
            return false;
        }
    } else if (key == "sun_light_color") {
        present.sunLightColor = true;
        if (!(file >> sunLightColor.r >> sunLightColor.g >> sunLightColor.b)) {
            return false;
        }
    } else if (key == "sun_light_intensity") {
        present.sunLightIntensity = true;
        if (!(file >> sunLightIntensity)) {
            return false;
        }
    } else if (key == "shader_demo") {
        present.postProcess = true;
        if (!(file >> postProcessEffect >> postProcessStrength >> postProcessParameter >>
              postProcessSplitPosition >> postProcessSplitView) ||
            (postProcessSplitView != 0 && postProcessSplitView != 1)) {
            return false;
        }
    } else if (key == "realtime_effect") {
        PendingRealtimeEffect effect;
        auto& effectStream = file;
        if (!(effectStream >> effect.id >> std::quoted(effect.path) >> effect.autoPlay >> effect.loop)) {
            return true;
        }
        std::string modifier;
        if (effectStream >> modifier; modifier == "skill") {
            char skillKey{};
            auto& skill = effect.skill;
            if (!(effectStream >> skillKey >> skill.forwardOffset >> skill.heightOffset >> skill.followPlayer) ||
                kPlayerSkillKeys.find(skillKey) == std::string_view::npos ||
                !std::isfinite(skill.forwardOffset) || !std::isfinite(skill.heightOffset)) {
                warnings.push_back("Invalid player skill binding: " + effect.path);
                return true;
            }
            if (effectStream >> modifier; modifier == "travel" &&
                (!(effectStream >> skill.travelSpeed >> skill.travelDelay) ||
                 !std::isfinite(skill.travelSpeed) || skill.travelSpeed <= 0.0f ||
                 !std::isfinite(skill.travelDelay) || skill.travelDelay < 0.0f || skill.followPlayer)) {
                warnings.push_back("Invalid player skill travel: " + effect.path);
                return true;
            }
            effect.skillIndex = kPlayerSkillKeys.find(skillKey);
            skill.nodeId = effect.id;
            effect.autoPlay = effect.loop = false;
        }
        pendingRealtimeEffects.push_back(std::move(effect));
    } else if (key == "particle_system_object") {
        int enabled = 0;
        int playOnAwake = 0;
        int looping = 0;
        int shape = 0;
        int blendMode = 0;
        PendingParticleSystem pending;
        ParticleSystemSettings& settings = pending.settings;
        auto& particleStream = file;
        if (!(particleStream >> pending.nodeId >> enabled >> playOnAwake >> looping
              >> settings.maxParticles >> settings.duration >> settings.emissionRate
              >> settings.startLifetime >> settings.lifetimeRandomness >> settings.startSpeed
              >> settings.speedRandomness >> settings.startSize >> settings.endSize
              >> settings.rotationSpeedDegrees >> settings.gravityModifier
              >> settings.position.x >> settings.position.y >> settings.position.z
              >> settings.emissionDirection.x >> settings.emissionDirection.y
              >> settings.emissionDirection.z >> settings.spreadDegrees >> settings.shapeRadius
              >> shape >> blendMode >> settings.startColor.r >> settings.startColor.g
              >> settings.startColor.b >> settings.startColor.a >> settings.endColor.r
              >> settings.endColor.g >> settings.endColor.b >> settings.endColor.a) ||
            (enabled != 0 && enabled != 1) ||
            (playOnAwake != 0 && playOnAwake != 1) ||
            (looping != 0 && looping != 1) ||
            shape < 0 || shape > static_cast<int>(ParticleSystemSettings::Shape::Ring) ||
            blendMode < 0 ||
            blendMode > static_cast<int>(ParticleSystemSettings::BlendMode::Additive)) {
            return false;
        }
        std::string texturePath;
        if (particleStream >> std::quoted(texturePath)) {
            settings.texturePath = resolveResourcePath(texturePath);
        }
        std::string mode;
        if (particleStream >> mode; mode == "flipbook") {
            // Retired atlas records must never turn into ordinary emitters.
            const auto message = "Skipped retired atlas effect for node " + std::to_string(pending.nodeId);
            warnings.push_back(message);
            return true;
        }
        settings.enabled = enabled != 0;
        settings.playOnAwake = playOnAwake != 0;
        settings.looping = looping != 0;
        settings.shape = static_cast<ParticleSystemSettings::Shape>(shape);
        settings.blendMode = static_cast<ParticleSystemSettings::BlendMode>(blendMode);
        pendingParticleSystems.push_back(std::move(pending));
    } else {
        if (record != "# VulkCore scene") extraRecords.push_back(record);
    }
    return true;
}

bool SceneSettings::finite() const {
    const bool finiteValues =
        std::isfinite(legacyTranslation.x) && std::isfinite(legacyTranslation.y) &&
        std::isfinite(legacyTranslation.z) && std::isfinite(legacyRotationDegrees.x) &&
        std::isfinite(legacyRotationDegrees.y) && std::isfinite(legacyRotationDegrees.z) &&
        std::isfinite(legacyScaleFactor);
    const bool finiteLightingValues =
        std::isfinite(cameraPosition.x) && std::isfinite(cameraPosition.y) &&
        std::isfinite(cameraPosition.z) &&
        std::isfinite(ambientLightColor.r) && std::isfinite(ambientLightColor.g) &&
        std::isfinite(ambientLightColor.b) && std::isfinite(ambientLightIntensity) &&
        std::isfinite(sunLightDirection.x) && std::isfinite(sunLightDirection.y) &&
        std::isfinite(sunLightDirection.z) && std::isfinite(sunLightColor.r) &&
        std::isfinite(sunLightColor.g) && std::isfinite(sunLightColor.b) &&
        std::isfinite(sunLightIntensity) && std::isfinite(postProcessStrength) &&
        std::isfinite(postProcessParameter) && std::isfinite(postProcessSplitPosition);
    const bool finiteNodeValues = std::all_of(
        pendingNodeAnimations.begin(),
        pendingNodeAnimations.end(),
        [](const PendingNodeAnimation& animation) {
            return std::isfinite(animation.initialDegrees.x) &&
                std::isfinite(animation.initialDegrees.y) &&
                std::isfinite(animation.initialDegrees.z) &&
                std::isfinite(animation.speedDegrees.x) &&
                std::isfinite(animation.speedDegrees.y) &&
                std::isfinite(animation.speedDegrees.z);
        }
    );
    const bool finiteNodeTransformValues = std::all_of(
        pendingNodeTransforms.begin(),
        pendingNodeTransforms.end(),
        [](const PendingNodeTransform& transform) {
            return std::isfinite(transform.translation.x) &&
                std::isfinite(transform.translation.y) &&
                std::isfinite(transform.translation.z) &&
                std::isfinite(transform.rotationDegrees.x) &&
                std::isfinite(transform.rotationDegrees.y) &&
                std::isfinite(transform.rotationDegrees.z) &&
                std::isfinite(transform.scaleFactor);
        }
    );
    const bool finiteWaterValues = std::all_of(
        pendingNodeWater.begin(),
        pendingNodeWater.end(),
        [](const PendingNodeWater& water) {
            return std::isfinite(water.settings.flowDirection.x) &&
                std::isfinite(water.settings.flowDirection.y) &&
                std::isfinite(water.settings.flowSpeed) &&
                std::isfinite(water.settings.flowStrength) &&
                std::isfinite(water.settings.flowTurbulence) &&
                std::isfinite(water.settings.waveScale) &&
                std::isfinite(water.settings.waveHeight);
        }
    );
    const bool finiteMaterialValues = std::all_of(
        pendingMaterials.begin(),
        pendingMaterials.end(),
        [](const PendingMaterial& pending) {
            const glm::vec4& color = pending.material.baseColor;
            return std::isfinite(color.r) && std::isfinite(color.g) &&
                std::isfinite(color.b) && std::isfinite(color.a) &&
                std::isfinite(pending.material.metallic) &&
                std::isfinite(pending.material.roughness) &&
                std::isfinite(pending.material.opacity) &&
                std::isfinite(pending.material.emissionColor.r) &&
                std::isfinite(pending.material.emissionColor.g) &&
                std::isfinite(pending.material.emissionColor.b) &&
                std::isfinite(pending.material.emissionStrength) &&
                std::isfinite(pending.material.waterShaderSettings.flowDirection.x) &&
                std::isfinite(pending.material.waterShaderSettings.flowDirection.y) &&
                std::isfinite(pending.material.waterShaderSettings.flowSpeed) &&
                std::isfinite(pending.material.waterShaderSettings.flowStrength) &&
                std::isfinite(pending.material.waterShaderSettings.flowTurbulence) &&
                std::isfinite(pending.material.waterShaderSettings.waveScale) &&
                std::isfinite(pending.material.waterShaderSettings.waveHeight);
        }
    );
    const auto finiteVector = [](const glm::vec3& value) {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    };
    const auto finiteColor = [](const glm::vec4& value) {
        return std::isfinite(value.r) && std::isfinite(value.g) &&
            std::isfinite(value.b) && std::isfinite(value.a);
    };
    const bool finiteParticleValues = std::all_of(
        pendingParticleSystems.begin(),
        pendingParticleSystems.end(),
        [&finiteVector, &finiteColor](const PendingParticleSystem& pending) {
            const ParticleSystemSettings& settings = pending.settings;
            return std::isfinite(settings.duration) &&
                std::isfinite(settings.emissionRate) &&
                std::isfinite(settings.startLifetime) &&
                std::isfinite(settings.lifetimeRandomness) &&
                std::isfinite(settings.startSpeed) &&
                std::isfinite(settings.speedRandomness) &&
                std::isfinite(settings.startSize) &&
                std::isfinite(settings.endSize) &&
                std::isfinite(settings.rotationSpeedDegrees) &&
                std::isfinite(settings.gravityModifier) &&
                finiteVector(settings.position) &&
                finiteVector(settings.emissionDirection) &&
                std::isfinite(settings.spreadDegrees) &&
                std::isfinite(settings.shapeRadius) &&
                finiteColor(settings.startColor) &&
                finiteColor(settings.endColor);
        }
    );
    if (!finiteValues || !finiteLightingValues || !finiteNodeValues ||
        !finiteNodeTransformValues || !finiteWaterValues || !finiteMaterialValues ||
        !finiteParticleValues) {
        return false;
    }
    return true;
}

} // namespace VulkCore
