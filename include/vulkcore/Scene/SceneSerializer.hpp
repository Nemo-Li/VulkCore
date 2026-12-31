#pragma once

#include "vulkcore/Scene/SceneDocument.hpp"
#include "vulkcore/Gameplay/PlayerSettings.hpp"
#include "vulkcore/Scene/SceneTypes.hpp"
#include "vulkcore/Renderer/ParticleSystem.hpp"
#include "vulkcore/Renderer/SceneEffects.hpp"
#include "vulkcore/Terrain/Grass.hpp"
#include "vulkcore/Terrain/RoadPaint.hpp"
#include "vulkcore/Terrain/ScenePlacement.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

#include <functional>
#include <iosfwd>

namespace VulkCore {

struct SceneResources {
    struct ModelResourceReference {
        std::filesystem::path path;
        std::optional<std::uint32_t> rootNodeId;
    };
    std::vector<ModelResourceReference> modelReferences;
    std::vector<BoneAttachment> attachments;
    std::optional<ForestPatch> forestPatch;
    std::vector<ForestSpecies> forestSpecies;
    std::filesystem::path terrainPath;
    std::filesystem::path placementLayoutPath;
    std::filesystem::path collisionPath;
    std::unordered_map<std::uint32_t, ColliderType> staticColliders;
    std::filesystem::path roadLayoutPath;
    std::filesystem::path waterPath;
    std::filesystem::path playerModelPath;
    std::filesystem::path mushroomModelPath;
    std::optional<glm::vec3> playerSpawnPosition;
    bool sceneHasSun = false;
    std::optional<bool> sceneHasSkybox;
    std::string skyboxImage;
    float grassHeightScale = 1.0f;
    bool terrainDetails = false;
    bool terrainMeadowShading = false;
    GrassGrowthSettings grassGrowth;
    bool sceneHasPlayer = true;
    bool sceneClickToMove = false;
    float playerMoveSpeedMultiplier = PlayerSettings::kDefaultMoveSpeedMultiplier;
    std::optional<float> playerCameraFollowDistance;
    std::optional<float> playerCameraHeight;
    RoadPaint savedRoadPaint;
    std::vector<TerrainRoadPath> savedRoadPaths;
    float savedOchreDirtRatio = kDefaultOchreDirtRatio;
    struct SavedAnimation {
        std::string clipName;
        std::uint32_t clipIndex = 0;
        int enabled = 0, looping = 0, playing = 0;
        float speed = 1.0f;
    };
    std::unordered_map<std::uint32_t, SavedAnimation> savedAnimations;
    std::unordered_map<std::uint32_t, EnemyPatrol> savedPatrols;
    std::unordered_map<std::uint32_t, CharacterCapsule> characterCapsules;
    std::vector<std::uint32_t> gravityNodeIds;
};

struct SceneSettings {
    glm::vec3 legacyTranslation{0.0f};
    glm::vec3 legacyRotationDegrees{0.0f};
    float legacyScaleFactor = 1.0f;
    bool hasLegacyTransformSettings = false;
    glm::vec3 cameraPosition{};
    glm::vec3 ambientLightColor{};
    float ambientLightIntensity{};
    glm::vec3 sunLightDirection{};
    glm::vec3 sunLightColor{};
    float sunLightIntensity{};
    std::uint32_t postProcessEffect{};
    float postProcessStrength{};
    float postProcessParameter{};
    float postProcessSplitPosition{};
    int postProcessSplitView{};
    struct PendingNodeAnimation {
        std::uint32_t nodeId = 0;
        bool enabled = false;
        glm::vec3 initialDegrees{0.0f};
        glm::vec3 speedDegrees{0.0f};
    };
    struct PendingNodeTransform {
        std::uint32_t nodeId = 0;
        glm::vec3 translation{0.0f};
        glm::vec3 rotationDegrees{0.0f};
        float scaleFactor = 1.0f;
    };
    struct PendingNodeRender {
        std::uint32_t nodeId = 0;
        bool enabled = true;
    };
    struct PendingRemovedNode {
        std::uint32_t nodeId = 0;
    };
    struct PendingNodeShaders {
        std::uint32_t nodeId = 0;
        ShaderConfiguration configuration;
    };
    struct PendingNodeWater {
        std::uint32_t nodeId = 0;
        WaterShaderSettings settings;
    };
    struct PendingMaterial {
        std::uint32_t materialIndex = 0;
        MaterialData material;
        bool keepEmbeddedBaseColor = false;
    };
    struct PendingMaterialTextures {
        std::uint32_t materialIndex = 0;
        std::filesystem::path normalTexturePath;
        std::filesystem::path specularTexturePath;
    };
    struct PendingNodeMaterial {
        std::uint32_t nodeId = 0;
        std::int32_t materialIndex = -1;
    };
    struct PendingParticleSystem {
        std::uint32_t nodeId = 0;
        ParticleSystemSettings settings;
    };
    std::vector<PendingNodeAnimation> pendingNodeAnimations;
    std::vector<PendingNodeTransform> pendingNodeTransforms;
    std::vector<PendingNodeRender> pendingNodeRenderSettings;
    std::vector<PendingRemovedNode> pendingRemovedNodes;
    std::vector<PendingNodeShaders> pendingNodeShaders;
    std::vector<PendingNodeWater> pendingNodeWater;
    std::vector<PendingMaterial> pendingMaterials;
    std::vector<PendingMaterialTextures> pendingMaterialTextures;
    struct MaterialEffect {
        std::uint32_t index;
        MaterialData settings;
    };
    std::vector<MaterialEffect> materialEffects;
    HdrSettings hdr;
    DistanceFogSettings fog;
    AuthoredView authored;
    std::optional<EffectCamera> effectCamera;
    glm::vec3 effectCameraTarget{0.0f};
    TransitionSettings transition;
    std::vector<PendingNodeMaterial> pendingNodeMaterials;
    std::vector<PendingParticleSystem> pendingParticleSystems;
    struct PendingRealtimeEffect {
        std::uint32_t id{};
        std::string path;
        bool autoPlay{}, loop{};
        std::optional<std::size_t> skillIndex;
        PlayerSkillEffect skill;
    };
    std::vector<PendingRealtimeEffect> pendingRealtimeEffects;
    std::vector<std::string> warnings;
    std::vector<std::string> extraRecords;

    // Imported defaults are only available after the resources have been assembled.
    struct Presence {
        bool cameraPosition{}, ambientLightColor{}, ambientLightIntensity{};
        bool sunLightDirection{}, sunLightColor{}, sunLightIntensity{}, postProcess{};
    } present;

private:
    friend struct SceneSource;
    bool parseRecord(const std::string& key, std::istream& file, const std::string& record,
                     const std::filesystem::path& configPath);
    bool finite() const;
};

struct SceneSource : SceneResources {
    SceneSettings settings;
    bool settingsValid = true;
    static SceneSource read(const std::filesystem::path& path);

private:
    void parse(std::istream& input, const std::filesystem::path& configPath);
};

enum class AssetType { File, Directory, FileOrDirectory };
std::filesystem::path resolveScenePath(const std::filesystem::path& scene,
                                       const std::filesystem::path& asset, AssetType type = AssetType::File);
std::string sceneReference(const std::filesystem::path& scene, const std::filesystem::path& path);

enum class SceneReferenceKind { Asset, Model, Forest, Placement, Texture };
using ScenePathMapper = std::function<std::string(SceneReferenceKind, const std::string&)>;
std::string rewriteSceneReferences(const std::string& input, const ScenePathMapper& map, bool omitRoads = false);

using MaterialIndexRemap = std::unordered_map<std::size_t, std::size_t>;

// CPU-only snapshot. Large vertex and texture arrays stay in the document.
struct SceneSnapshot {
    explicit SceneSnapshot(const SceneDocument& scene) : document(scene) {}

    const SceneDocument& document;
    SceneResources resources;
    SceneSettings settings;
    MaterialIndexRemap materialIndices;
    std::vector<PlacementBatch> placements;
    bool hasTerrain = false;
    bool hasRoadMesh = false;

    void write(std::ostream& file, const std::filesystem::path& target) const;
    void save(const std::filesystem::path& target) const;
};

} // namespace VulkCore
