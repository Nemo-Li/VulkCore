#pragma once

#include "vulkcore/Editor/EditorSession.hpp"
#include "vulkcore/Editor/BrowserModel.hpp"
#include "vulkcore/Renderer/Texture.hpp"
#include "vulkcore/Utils/SbfresLoader.hpp"

namespace VulkCore {

class Renderer;
enum class EditorFileType;

class DesktopEditor : public EditorSession {
    friend class Renderer;
public:
    DesktopEditor(Renderer& backend, SceneSession& session) : backend_(backend), session_(session) {}
    void selectResource(const std::filesystem::path& path);
    bool resourcePreviewVisible() const;
    void initializeResourceBrowser(const std::filesystem::path& root);
    void queueEditorDrop(std::vector<std::filesystem::path> paths, double x, double y);
    void queueSceneOpen(const std::filesystem::path& path);
    void queueModelViewerDrop(std::vector<std::filesystem::path> paths);
    enum class SceneEditTool { LocatePlayer, RoadBrush, SelectTransform, PlaceModels };
    const SceneSession& scene() const { return session_; }
    const ModelNode* selection() const { return selectedNode_ ? session_.node(*selectedNode_) : nullptr; }
    glm::vec4 viewport() const { return sceneEditorViewport_; }
    void activateTool(SceneEditTool tool);
    void queueModelDrop(const std::filesystem::path& path);
    bool paintRoad(glm::vec2 point, bool continuing);
    void processCommands();

private:
    Renderer& backend_;
    SceneSession& session_;
    std::vector<std::filesystem::path> viewerDropPaths_;
    std::string viewerFilename_;
    std::string viewerAnimationFilename_;
    std::string viewerError_;
    std::size_t viewerModelIndex_ = 0;
    std::optional<std::size_t> viewerShapeIndex_;
    bool viewerHasSurface_ = false;
    struct ViewerPoint {
        std::uint32_t nodeId;
        std::uint32_t vertexIndex;
    };
    std::vector<ViewerPoint> viewerPoints_;
    bool viewerShowingTextures_ = false;
    struct ViewerTextures {
        SbfresTextureArchive archive;
        std::string filename;
        std::string error;
        std::size_t index = 0;
        std::uint32_t layer = 0;
        bool showAlpha = false;
        bool reload = false;
        std::unique_ptr<Texture> image;
        VkDescriptorSet descriptor = VK_NULL_HANDLE;
    } viewerTextures_;
    enum class PlacementClick { Select, SetCenter, MoveInstance };
    PlacementClick placementClick_ = PlacementClick::Select;
    std::optional<std::size_t> selectedPlacement_;
    int placementInstanceIndex_ = 1;
    int placementCount_ = 1;
    float placementRadius_ = 25.0f;
    float placementScale_ = 1.0f;
    glm::vec2 placementCenter_{0.0f};
    struct PendingPlacementImport {
        std::filesystem::path path;
        glm::vec2 screen;
        std::optional<glm::vec2> point;
    };
    std::vector<PendingPlacementImport> placementImports_;
    std::string placementStatus_;
    SceneEditTool sceneEditTool_ = SceneEditTool::SelectTransform;
    struct ModelDrag {
        NodeRef model;
        glm::vec3 point, normal;
        int axis = -1;
        glm::vec2 screenStep{0};
    };
    struct MoveGizmo {
        NodeRef model;
        glm::vec2 origin;
        std::array<glm::vec2, 3> directions;
        std::array<float, 3> pixelsPerUnit;
        int hit(glm::vec2 mouse) const;
    };
    std::optional<MoveGizmo> gizmo_;
    void drawMoveGizmo(const glm::mat4& clipFromScene, glm::vec3 center);
    struct CameraPose { glm::vec3 position, target; };
    std::optional<CameraPose> originalView_;
    std::optional<ModelDrag> modelDrag_;
    bool beginModelDrag();
    struct TerrainEditorCamera {
        glm::vec3 originalPosition;
        glm::vec3 originalTarget;
        float yaw;
        float pitch;
        float distance;
        bool dragging = false;
        bool panning = false;
    };
    std::optional<TerrainEditorCamera> terrainEditorCamera_;
    bool terrainEditorTopDown_ = false;
    bool roadBrushDragging_ = false;
    bool terrainViewportOwnsInput_ = false;
    bool roadStrokeHasPoint_ = false;
    RoadSurface roadBrushSurface_ = RoadSurface::Mud;
    float roadBrushRadius_ = RoadPaint::kDefaultRadius;
    glm::vec4 sceneEditorViewport_{0.0f}; // left, top, right, bottom in ImGui coordinates
    BrowserModel resourceBrowser_;
    struct EditorFilePicker {
        std::string title;
        EditorFileType type{};
        std::filesystem::path directory;
        std::array<char, 2048> path{};
        std::function<void(const std::filesystem::path&)> accept;
    } editorFilePicker_;
    struct EditorShaderDialog {
        ShaderStage stage = ShaderStage::Vertex;
        std::string family;
        std::string chosen;
        std::optional<std::uint32_t> material;
        std::string source;
        std::string original;
        std::string status;
        std::vector<std::string> candidates;
    } editorShader_;
    bool editorShaderRequested_ = false;
    bool editorShaderApplyRequested_ = false;
    std::array<char, 128> materialNameBuffer_{};
    std::int32_t materialNameMaterialIndex_ = -1;
    std::array<char, 512> materialTexturePathBuffer_{};
    std::int32_t materialTexturePathMaterialIndex_ = -1;
    std::array<char, 512> materialNormalTexturePathBuffer_{};
    std::int32_t materialNormalTexturePathMaterialIndex_ = -1;
    std::array<char, 512> materialSpecularTexturePathBuffer_{};
    std::int32_t materialSpecularTexturePathMaterialIndex_ = -1;
    std::string materialEditorContext_;

    bool drawModelViewerUi();
    void loadModelViewerDrop();
    void selectViewerModel(std::size_t index);
    void selectViewerShape(std::optional<std::size_t> shape);
    void fitViewerModel();
    void drawViewerPoints(const glm::mat4& clipFromScene);
    void drawViewerTextures();
    void updateViewerTexture();
    void destroyViewerTexture();
    bool drawGameEditor();
    void queueSceneClose();
    void setSceneEditMode(bool enabled);
    void drawRoadBrushControls();
    void drawTerrainEditorViewControl();
    void updateTerrainEditorCamera(float deltaSeconds, bool viewportHovered);
    void updateTerrainEditorTool(const glm::mat4& clipFromScene, bool viewportHovered);
    bool movePlayerSpawn(const glm::vec2& position);
    void drawPlacementControls();
    void updatePlacementTool(const glm::mat4& clipFromScene, bool overScene);
    void processPlacementImports();
    void selectPlacement(std::size_t index);
    void applyPlacement(glm::vec2 center, bool reroll);
    std::vector<PlacementFootprint> placementObstacles(std::optional<std::size_t> exclude);
    glm::vec3 updateGameEditorSelection(float deltaSeconds, bool viewportHovered);
    bool showCollider_ = false;
    void drawGameSelectionOutline(const glm::mat4& clipFromScene);
    void drawResourceBrowser();
    bool editorDeletePressed() const;
    void acceptSceneModelDrop();
    void processSceneModelDrop();
    void drawResourcePreview();
    void drawGameInspector();
    void changeEditorMaterialTexture(std::uint32_t index, const std::filesystem::path& path);
    void drawGameOutliner();
    void openEditorFilePicker(const char* title, EditorFileType type, const std::filesystem::path& directory,
                              std::function<void(const std::filesystem::path&)> accept);
    void drawEditorFilePicker();
    void drawEditorTexture(const char* label, const std::filesystem::path& path,
                           const std::filesystem::path& defaultPath,
                           std::function<void(const std::filesystem::path&)> accept);
    void drawEditorMaterial(std::uint32_t index, std::string_view family);
    void drawEditorShader(ShaderStage stage, const std::string& name, std::string_view family,
                          std::optional<std::uint32_t> material = std::nullopt);
    void drawEditorShaderDialog();
    void applyEditorShader();
    void drawEquipment(std::uint32_t owner);
    void drawEnemyPatrol(const ModelNode& modelRoot);
    void drawMaterialControls(
        MaterialData& material,
        std::int32_t materialKey,
        bool& shouldSaveSettings,
        const std::filesystem::path* modelResourcePath = nullptr
    );
    void drawSkeletalAnimationControls(const ModelNode& node, bool& shouldSaveSettings);
    void drawParticleSystemControls(std::uint32_t nodeId, bool& shouldSaveSettings, ModelNode* node = nullptr);
};

} // namespace VulkCore
