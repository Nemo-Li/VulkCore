#pragma once

#include "vulkcore/Runtime/FrameCoordinator.hpp"
#include "vulkcore/Gameplay/PlayerAudio.hpp"
#include "vulkcore/Render/RenderExtract.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"

#include "vulkcore/Scene/SceneDocument.hpp"
#include "vulkcore/Session/SceneSession.hpp"
#include "vulkcore/Editor/EditorSession.hpp"
#ifdef VULKCORE_DESKTOP_EDITOR
#include "vulkcore/Editor/DesktopEditor.hpp"
#endif
#include "vulkcore/Core/Config.hpp"
#include "vulkcore/Gameplay/Player.hpp"
#include "vulkcore/Gameplay/SwordWave.hpp"
#include "vulkcore/Renderer/Mesh.hpp"
#include "vulkcore/Renderer/SceneEffects.hpp"
#include "vulkcore/Renderer/ParticleSystem.hpp"
#include "vulkcore/Renderer/Texture.hpp"
#include "vulkcore/Terrain/Grass.hpp"
#include "vulkcore/Terrain/MeadowDetails.hpp"
#include "vulkcore/Terrain/ScenePlacement.hpp"
#include "vulkcore/Terrain/RoadPaint.hpp"
#include "vulkcore/Utils/SbfresLoader.hpp"

#include "vulkcore/Platform/Window.hpp"


namespace VulkCore {

class Buffer;
class PhysicsWorld;
class SwapChain;
class VulkanContext;
class TerrainScene;
class HdrComposition;
class RealtimeEffect;
class SceneLoadTask;
struct TerrainMeshData;
enum class EditorFileType;
#ifdef VULKCORE_HAS_EFFECT_EDITOR
class EffectEditorView;
#endif
struct UniformBufferObject;

class Renderer {
public:
    enum class Mode { Scene, ModelViewer };

    explicit Renderer(
        Window* window,
        const std::filesystem::path& startupScene = {},
        bool hideTools = false,
        const std::function<void()>& onSceneLoading = {},
        Mode mode = Mode::Scene
    );
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // Returns true once the presentation queue accepts the frame.
    bool drawFrame();
    const FrameMetrics& enableFrameMetrics() { return gpu_.frames.enableMetrics(); }
    bool loadingScene() const { return sceneLoad_ != nullptr; }
    bool sceneLoadFailed() const { return sceneStatusFailed_; }
    std::uint64_t swapchainGeneration() const { return gpu_.swapchainGeneration; }
    void notifyResize() { gpu_.frames.framebufferResized_ = true; }
    bool saveSceneResource(const std::filesystem::path& path);
    void setFullscreen(bool enabled) {
        fullscreen_ = enabled;
        if (enabled) editor_.sceneEditMode_ = false;
    }
    bool hasPendingSceneClose() const { return session_.pending() == SceneChange::Close; }
    void setTerrainFrustumCullingEnabled(bool enabled) { terrainFrustumCullingEnabled_ = enabled; }
    void queueStartupScene(const std::filesystem::path& path);
#ifdef VULKCORE_DESKTOP_EDITOR
    DesktopEditor& desktopEditor() { return editor_; }
#endif
    void captureTransitionFrame(float progress, float time, const std::filesystem::path& output, bool castQ = false);

private:
    friend class FrameCoordinator;
    VulkanRenderer gpu_;
    FrameCoordinator coordinator_;
    bool frameFailed_ = false;
    void beforeFrame();
    std::optional<PresentStatus> acquireFrame(FrameTicket& ticket);
    bool prepareCapture();
    bool loadingFrame() const { return sceneLoad_ != nullptr; }
    FrameTiming frameTiming() const;
    void simulateFrame(const FrameTiming&, bool hovered, FrameStorage&);
    RenderPacket extractFrame(const FrameTiming&, bool hovered, FrameStorage&);
    PresentStatus submitFrame(FrameTicket&&, const RenderPacket&);
    void abandonFrame() { frameFailed_ = true; }
    void logCapture(bool hdr, bool directSdr, bool needsOpaqueSnapshot,
        std::uint32_t postProcessEffect, std::uint32_t materialCount) const;

    bool toolUiVisible() const {
#ifndef VULKCORE_DESKTOP_EDITOR
        return false;
#else
        return !fullscreen_ && (toolUiVisible_ || hasPendingSceneClose());
#endif
    }


    struct ResourcePreview : PreviewResources {
        MeshData mesh;
        std::array<VkDescriptorSet, kMaxFramesInFlight> images{};
        std::filesystem::path model, animation, requestedModel;
        std::vector<std::filesystem::path> modelChoices;
        std::size_t modelIndex = 0;
        glm::vec3 camera{0.0f, 0.0f, 4.0f};
        std::string message;
        bool reload = false;
        bool draw = false;
        bool targetsFailed = false;
    };


    struct ModelResourceCacheEntry {
        std::shared_ptr<MeshData> mesh;
        std::vector<std::filesystem::path> texturePaths;
        std::string error;
    };

    void initializeImGui();
    void shutdownImGui();
    bool buildImGuiFrame();
    void buildSceneLoadingFrame();
    std::optional<glm::vec3> terrainHitAtMouse(const glm::mat4& clipFromScene) const;
    std::optional<glm::vec3> terrainHitAtScreen(const glm::mat4& clipFromScene, glm::vec2 screen) const;
    static DecodedTexturePixels bakeMiniMap(const TerrainScene& terrain, const std::atomic<bool>* cancelled);
    void destroyMiniMap();
    bool drawMiniMap(const glm::vec2& viewportOrigin, const glm::vec2& viewportSize);
    bool canIssuePlayerMove() const;
    void issuePlayerMove(const glm::vec3& destination);
    void updatePlayerMoveClick(const glm::mat4& clipFromScene, bool viewportHovered);
    void appendMushrooms(const glm::vec3& right, const glm::vec3& up, std::size_t limit);
    void appendEnemyStones(const glm::vec3& cameraRight, const glm::vec3& cameraUp, std::size_t maximumVertices);
    void appendPlayerMoveMarker(float deltaSeconds);
    void importRealtimeEffect(const std::filesystem::path& path);
    void frameRealtimeEffect(const ModelNode& node);
    void loadResourcePreview();
    void createResourcePreviewBuffers();
    void destroyResourcePreviewBuffers();
    void createResourcePreviewTargets();
    void destroyResourcePreviewTargets();
    PreviewView previewView() const;
    void applySkyboxTexture(const std::filesystem::path& path);
    struct TerrainMaterialImages {
        DecodedTexturePixels albedo;
        TextureColorSpace albedoColorSpace = TextureColorSpace::Srgb;
        DecodedTexturePixels maps;
        DecodedTexturePixels macroAlbedo;
        DecodedTexturePixels rockCoverage;
        std::vector<int> layerForTile;
        std::vector<std::uint8_t> missingIds;
        std::array<glm::vec3, 256> detailMaterials{};
        glm::ivec3 roadMaterialLayers{-1}; // x = dirt/mud, y = gravel/soil+stone, z = grass
        glm::ivec3 meadowRockLayers{-1}; // cliff, grass-covered cliff, mossy rock
    };
    static TerrainMaterialImages decodeTerrainMaterials(const TerrainScene& terrain,
        const std::filesystem::path& terrainRoot, const std::atomic<bool>* cancelled);
    struct TerrainWaterImages {
        DecodedTexturePixels palette;
        DecodedTexturePixels waves;
    };
    static std::optional<TerrainWaterImages> decodeTerrainWater(const std::filesystem::path& terrainRoot);
    struct TerrainGrassImages {
        std::array<EmbeddedTextureData, 3> images;
        GrassCoverMask coverMask;
        DecodedTexturePixels groundCover;
        DecodedTexturePixels details;
        std::vector<TerrainDetailVariant> detailVariants;
        std::string detailWarning;
    };
    static std::optional<TerrainGrassImages> decodeTerrainGrass(
        const std::filesystem::path& terrainRoot, bool terrainDetails);
    SceneLoadTask uploadTerrainGrass(TerrainGrassImages images);
    void loadResourceSettings();
    void applySceneSettings(SceneSettings& parsed, std::size_t firstUnmappedMaterial);
    SceneSnapshot sceneSnapshot(const std::filesystem::path& target) const;
    void initializeEmptyScene();
    void appendTerrainToScene(const TerrainMeshData& terrainMesh);
    void appendRoadToScene(const TerrainMeshData& roadMesh);
    void appendWaterToScene(const TerrainMeshData& waterMesh);
    void appendPlayerToScene();
    void appendGrassToScene(const TerrainScene& terrain, bool terrainDetails);
    void buildForest(const TerrainScene& terrain);
    std::size_t appendStaticModel(MeshData mesh);
    std::size_t meadowTreeModel(const std::filesystem::path& recipe, std::string_view group);
    std::size_t placementModel(const std::filesystem::path& path);
    void refreshPlacementInstances();
    void loadPlacementLayout(const std::filesystem::path& path);
    void loadMushroomModel(const std::filesystem::path& path);
    void updateMushroomInstances();
    void updateGrassCoverage();
    void updatePlayerController(float deltaSeconds, bool viewportHovered, bool castQ = false);
    void capturePlayerAfterimage();
    void updatePlayerAfterimages(float deltaSeconds);
    void clearPlayerAfterimages();
    void updatePlayerCamera();
    void clearSceneData(bool rebuildResources = true);
    const SceneModelResource* sceneModelResourceForNode(const ModelNode& node) const;
    void recalculateSceneBounds();
    void appendImportedModel(
        MeshData importedMesh,
        const std::filesystem::path& path,
        std::optional<std::uint32_t> preferredRootNodeId,
        bool playerModel,
        bool updateBounds
    );
    void synchronizeModelResourceMaterial(
        const std::filesystem::path& path,
        std::size_t materialIndex,
        const MaterialData& material
    );
    void refreshModelResourceCacheFromScene(const std::filesystem::path& path);
    void discoverModelTextureResources(
        const std::filesystem::path& modelPath,
        ModelResourceCacheEntry& cache
    );
    bool createNewEmptyScene();
    std::filesystem::path createSceneFile();
    void discoverSceneResources();
    // Positions use the same scene-world units as ordinary particle objects.
    bool playRealtimeEffect(std::uint32_t nodeId, std::optional<glm::vec3> worldPosition = std::nullopt);
    bool stopRealtimeEffect(std::uint32_t nodeId);
    bool loadSceneResource(const std::filesystem::path& path);
    SceneLoadTask loadSceneSteps(std::filesystem::path path, bool incremental);
    void advanceSceneLoad();
    void configureHdrComposition();
    void updateTransition(float seconds);
    void updateCameraOrbit(bool viewportHovered);
    glm::vec3 realtimeEffectSceneUp() const;
    void restoreSceneCamera();
    void updateBoundingBoxVertices();
    void addRealtimeEffect(std::uint32_t id, const std::filesystem::path& path);
    void loadRealtimeEffect(std::uint32_t id, const std::filesystem::path& path, bool autoPlay, bool loop);
    bool realtimeNeedsOpaqueSnapshot() const;
    bool hasActiveRealtimePost(bool afterBloom) const;
    void updateRealtimeEffects(float dt);
    void prepareRealtimeEffects(UniformBufferObject& scene);
    bool hasRealtimePostEffects() const;
    HdrSettings realtimeHdrSettings(bool includeInactive) const;
    void invalidateRealtimeEffectPipelines();
    bool drawRealtimeEffectControls(ModelNode& node);
    void collectRealtimeEffects(SceneSettings& settings, const std::filesystem::path& target) const;
    std::unordered_map<std::uint32_t, std::shared_ptr<RealtimeEffect>> realtimeEffects_;
    void createParticleTextures();
    void loadParticleTexture(std::uint32_t nodeId);
    void updateParticleSystems(
        float deltaSeconds,
        const glm::vec3& cameraRight,
        const glm::vec3& cameraUp
    );
    void createTornadoPreview();
    void updatePlayerSkillEffects();
    void advanceSwordCuts(float dt);
    void appendSwordSparks(std::size_t limit);
    bool sweepSword(const SwordSweep& sweep);
    void extractSwordCuts(RenderWorldView& world, RenderPacket& packet);
    void applySwordKick(UniformBufferObject& camera) const;
    struct SwordState {
        struct Piece {
            glm::vec3 pivot, axis, slide;
            float angle, drop, age;
            std::optional<std::size_t> rockBody;
            std::vector<DrawItem> lower, upper;
        };
        std::vector<Piece> pieces;
        std::vector<DrawItem> draws;
        std::vector<Vertex> vertices;
        std::unordered_set<std::uint32_t> hiddenNodes;
        std::unordered_set<const ForestInstance*> felled;
        glm::vec3 origin{0}, forward{0,0,1};
        float releaseAge = 10.f, contactAge = 10.f;
        std::optional<std::uint32_t> material;
    } sword_;
    std::uint64_t sliceRevision_ = 0;
    bool removeSceneNodeById(std::uint32_t nodeId, bool authored = false);
    void updateSceneNodeTransforms(float elapsedSeconds, float deltaSeconds, const glm::vec3& editMovement);
    SkeletalAnimationInstance* sceneAnimation(std::uint32_t rootNodeId);
    void configurePlayerRunAnimation();
    void updateSkeletalAnimations(float deltaSeconds, FrameStorage& storage);
    glm::mat4 transformForSceneNode(std::uint32_t nodeId) const;
    bool isSceneNodeRenderEnabled(std::uint32_t nodeId) const;
    glm::mat4 particleObjectTransform(const ModelNode& node) const;
    glm::mat4 playerVisualTransform() const;
    void updateSunShadowUniforms(UniformBufferObject& frame);
    void createSunMesh(
        const ModelNode* preservedNode = nullptr,
        const MaterialData* preservedMaterial = nullptr
    );
    void removeSunMesh();
    void rebuildSceneGeometryResources();
    void createVertexBuffer();
    SceneLoadTask createVertexBufferSteps();
    void createMaterialTextures();
    void bindSceneMaterials();
    SceneLoadTask createMaterialTextureSteps(bool incremental);
    void createSkyboxTexture();
    void rebuildMaterialResources();
    void updateRoadIndex();
    bool terrainEditorActive() const;
    void updateCameraBasis();
    std::optional<glm::mat4> buildCamera(UniformBufferObject& ubo);
    bool importModelResource(
        const std::filesystem::path& path,
        std::optional<std::uint32_t> preferredRootNodeId = std::nullopt,
        bool playerModel = false,
        bool rebuildResources = true
    );
    void discoverModelResources();
    void selectModelResource(const std::filesystem::path& path);
    SceneLoadTask prepareScenePipelines(bool incremental);
    std::uint32_t materialIndexForPart(const MeshPart& part) const;
    std::int32_t inheritedMaterialOverrideForSceneNode(std::uint32_t nodeId) const;


    Window* window_ = nullptr;
    Mode mode_ = Mode::Scene;
    std::chrono::steady_clock::time_point startTime_;

    HdrSettings hdrSettings_;
    DistanceFogSettings distanceFogSettings_;
    AuthoredView authoredView_;
    bool cameraOrbitDragging_ = false;
    TransitionSettings transitionSettings_;
    TransitionPlayer transitionPlayer_;
    glm::vec3 transitionCameraStart_{0.0f};
    float transitionCameraBaseDistance_ = 0.0f;
    float transitionCameraDistance_ = 0.0f;
    float transitionCameraOffset_ = 0.0f;
    float transitionCameraFov_ = 45.0f;
    bool transitionHeld_ = false;
    std::filesystem::path fixedFrameOutput_;
    bool captureQ_ = false;
    static constexpr std::size_t kSunShadowCascadeCount = 3;
    SceneSession session_;
#ifdef VULKCORE_DESKTOP_EDITOR
    friend class DesktopEditor;
    DesktopEditor editor_{*this, session_};
#else
    EditorSession editor_;
#endif
    std::optional<ForestPatch> forestPatch_;
    std::vector<ForestSpecies> forestSpecies_;
    std::vector<ForestModel> forestModels_;
    std::vector<ForestInstance> forestInstances_;
    std::map<std::filesystem::path, std::size_t> placementModels_;
    std::vector<ForestInstance> placementInstances_;
    std::vector<ForestInstance> mushroomInstances_;
    std::filesystem::path mushroomModelResourcePath_;
    std::size_t mushroomModelIndex_ = std::numeric_limits<std::size_t>::max();
    std::unique_ptr<TerrainScene> terrainScene_;
    float ochreDirtRatio_ = kDefaultOchreDirtRatio;
    std::uint64_t roadIndexRevision_ = 0;
    std::vector<std::uint32_t> roadIndex_;
    GrassCoverage grassCoverage_;
    MeadowDetails meadowDetails_;
    std::optional<std::size_t> meadowDetailModel_;
    std::uint64_t meadowDetailRevision_ = 0;
    std::uint64_t grassRevision_ = 0;
    bool terrainFrustumCullingEnabled_ = true;
    std::size_t terrainDrawCandidates_ = 0;
    std::size_t terrainDrawCulled_ = 0;
    std::unique_ptr<PhysicsWorld> physicsWorld_;
    std::filesystem::path terrainResourcePath_;
    std::filesystem::path roadLayoutPath_;
    std::size_t inlineRoadPathCount_ = 0;
    std::filesystem::path waterResourcePath_;
    PlayerController playerController_;
#ifndef VULKCORE_OHOS
    std::unique_ptr<PlayerAudio> playerAudio_;
    std::unique_ptr<PlayerAudio> sceneMusic_;
    bool basicAttackPressed_ = false;
#endif
    bool playerClickToMove_ = false;
    struct PlayerMoveMarker {
        glm::vec3 position;
        float age = 0.0f;
    };
    std::optional<PlayerMoveMarker> playerMoveMarker_;
#ifdef VULKCORE_DESKTOP_EDITOR
    std::optional<glm::mat4> playerAimClip_;
#endif
    static constexpr std::size_t kMoveMarkerStrokes = 3;
    static constexpr std::size_t kMoveMarkerStrokeSegments = 12;
    static constexpr std::size_t kMoveMarkerSwordMaxFaces = 48;
    static constexpr std::size_t kMoveMarkerVertexCount =
        6 * (kMoveMarkerStrokes * kMoveMarkerStrokeSegments + kMoveMarkerSwordMaxFaces);
    std::optional<glm::vec3> playerSpawnPosition_;
    std::filesystem::path playerModelResourcePath_;
    float playerModelAutoScale_ = 1.0f;
    float playerModelGroundOffset_ = 0.0f;
    static constexpr float kDashAfterimageInterval = 0.07f;
    std::array<PlayerAfterimage, 8> playerAfterimages_;
    float nextPlayerAfterimageSample_ = PlayerController::kDashDurationSeconds;
    std::array<std::optional<PlayerSkillEffect>, kPlayerSkillCount> playerSkillEffects_;
    glm::vec3 modelCenter_{0.0f};
    float modelScale_ = 1.0f;
    std::vector<ParticleVertex> particleVertices_;
    std::vector<ParticleDrawRange> particleDrawRanges_;
    std::filesystem::path skyboxTexturePath_;
    bool skyboxEnabled_ = false;
    float grassHeightScale_ = 1.0f;
    bool terrainDetailsEnabled_ = false;
    bool terrainMeadowShading_ = false;
    std::vector<glm::vec4> terrainCrowns_;
    GrassGrowthSettings grassGrowth_;
    bool screenshotKeyDown_ = false;

    bool imguiInitialized_ = false;
    bool toolUiVisible_ = true;
    bool fullscreen_ = false;
    bool miniMapVisible_ = true;
    float miniMapZoom_ = 3.0f;
    std::unique_ptr<Texture> miniMapTexture_;
    VkDescriptorSet miniMapDescriptor_ = VK_NULL_HANDLE;
    bool screenshotFromToolbar_ = false;
#ifdef VULKCORE_HAS_EFFECT_EDITOR
    bool effectEditorSelected_ = false;
    bool selectSceneWorkspace_ = false;
    std::unique_ptr<EffectEditorView> effectEditorView_;
#endif
#ifdef VULKCORE_DESKTOP_EDITOR
    ResourcePreview resourcePreview_;
#endif
    std::unique_ptr<SceneLoadTask> sceneLoad_;
    std::filesystem::path loadingScenePath_;
    std::atomic<bool> sceneLoadCancelled_{false};
    bool sceneLoadApplying_ = false;
    glm::vec3 cameraPosition_{0.0f, 0.0f, 4.0f};
    glm::vec3 cameraForward_{0.0f, 0.0f, -1.0f};
    glm::vec3 cameraRight_{1.0f, 0.0f, 0.0f};
    glm::vec3 cameraUp_{0.0f, 1.0f, 0.0f};
    bool cameraBasisInitialized_ = false;
    glm::vec3 cameraTarget_{0.0f};
    std::optional<EffectCamera> effectCamera_;
    struct SceneCamera {
        glm::vec3 position;
        glm::vec3 target;
        std::optional<EffectCamera> framing;
    };
    std::optional<SceneCamera> previousSceneCamera_;
    glm::vec3 ambientLightColor_{0.18f, 0.21f, 0.24f};
    float ambientLightIntensity_ = 1.0f;
    glm::vec3 sunLightDirection_{0.45f, 0.55f, 0.75f};
    glm::vec3 sunLightColor_{0.82f, 0.86f, 0.9f};
    float sunLightIntensity_ = 1.0f;
    std::uint32_t postProcessEffect_ = 0;
    float postProcessStrength_ = 1.0f;
    float postProcessParameter_ = 0.5f;
    float postProcessSplitPosition_ = 0.5f;
    bool postProcessSplitView_ = false;
    std::uint32_t sunNodeId_ = 0;
    std::uint32_t sunMaterialIndex_ = 0;
    std::uint32_t sunPartIndex_ = 0;
    std::uint32_t sunVertexStart_ = 0;
    std::uint32_t sunIndexStart_ = 0;
    bool sunPresent_ = false;
    ModelNode* selectedModelNode() {
        return editor_.selectedNode_ ? session_.document_.resolve(*editor_.selectedNode_) : nullptr;
    }
    const ModelNode* selectedModelNode() const {
        return editor_.selectedNode_ ? session_.document_.resolve(*editor_.selectedNode_) : nullptr;
    }
    enum class ResourceSelectionType : std::uint8_t {
        Model = 0,
        Material,
        Texture,
    };
    enum class ResourceTextureSlot : std::uint8_t {
        BaseColor = 0,
        Normal,
        Specular,
    };
    std::array<char, 1024> modelImportPathBuffer_{};
    std::filesystem::path assetsDirectory_;
    std::vector<std::filesystem::path> modelResourcePaths_;
    std::uint32_t nextSceneModelInstanceIndex_ = 0;
    std::filesystem::path selectedModelResourcePath_;
    std::shared_ptr<MeshData> selectedModelPreview_;
    std::string selectedModelPreviewError_;
    std::unordered_map<std::string, ModelResourceCacheEntry> modelResourceCache_;
    std::filesystem::path scenesDirectory_;
    std::vector<std::filesystem::path> sceneResourcePaths_;
    std::array<char, 512> scenePathBuffer_{};
    std::string sceneStatus_;
    bool sceneStatusFailed_ = false;
    std::vector<std::string> sceneResourceWarnings_;
    ResourceSelectionType selectedResourceType_ = ResourceSelectionType::Model;
    ResourceTextureSlot selectedResourceTextureSlot_ = ResourceTextureSlot::BaseColor;
    std::int32_t selectedResourceMaterialIndex_ = -1;
    std::string resourceImportStatus_;
    bool resourceImportFailed_ = false;
    std::array<Vertex, 24> boundingBoxVertices_{};
    std::unordered_map<std::uint32_t, ParticleSystem> particleSystems_;
    std::array<char, 512> particleTexturePathBuffer_{};
    std::uint32_t particleTexturePathNodeId_ = std::numeric_limits<std::uint32_t>::max();
    glm::mat4 tornadoPreviewTransform_{1.0f};
    float lastFrameElapsedSeconds_ = 0.0f;

    static constexpr std::uint32_t kMaximumParticleSystems = 16;
};

} // namespace VulkCore
