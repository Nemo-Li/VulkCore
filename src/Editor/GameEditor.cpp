#include "vulkcore/Renderer/Renderer.hpp"
#include "../Renderer/RendererPrivate.hpp"
#include "../Renderer/ScreenRay.hpp"
#include "vulkcore/Editor/ModelPicking.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <imgui.h>
#include <utility>
#include <glm/gtc/matrix_transform.hpp>

#if defined(VULKCORE_HAS_EFFECT_EDITOR) || defined(_WIN32)
#include "../Platform/EffectEditorView.hpp"
#endif

#ifndef VULKCORE_OHOS
#include "../Platform/EditorFileDialog.hpp"
#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

#include <imgui_internal.h>

namespace VulkCore {
using namespace renderer_detail;
namespace {

constexpr ImVec4 kTransparent{0.0f, 0.0f, 0.0f, 0.0f};
constexpr ImVec4 kEditorBorder{0.43f, 0.43f, 0.50f, 0.50f};
constexpr ImVec4 kEditorPopup{0.055f, 0.065f, 0.08f, 0.86f};
constexpr float kPanelMargin = 16.0f;
constexpr ImVec4 kEditorFailure{1.0f, 0.65f, 0.46f, 1.0f};

} // namespace

void DesktopEditor::queueSceneOpen(const std::filesystem::path& path) {
    if (backend_.sceneLoad_) return;
    std::error_code error;
    if (!isSceneResourcePath(path) || !std::filesystem::is_regular_file(path, error)) {
        backend_.sceneStatusFailed_ = true;
        backend_.sceneStatus_ = "Choose an existing .scene file.";
        return;
    }
    backend_.queueStartupScene(path);
    backend_.toolUiVisible_ = true;
}

void DesktopEditor::queueSceneClose() {
    if (session_.pending() != SceneChange::None || !backend_.fixedFrameOutput_.empty() ||
        (session_.document().path.empty() && !session_.dirty())) {
        return;
    }
    session_.request(SceneChange::Close);
#ifdef VULKCORE_HAS_EFFECT_EDITOR
    backend_.selectSceneWorkspace_ = true;
#endif
}

void DesktopEditor::openEditorFilePicker(const char* title, EditorFileType type,
                                    const std::filesystem::path& directory,
                                    std::function<void(const std::filesystem::path&)> accept) {
#if defined(__APPLE__) || defined(_WIN32)
    const auto path = pickEditorFile(title, type, directory);
    if (!path.empty()) accept(path);
#else
    editorFilePicker_ = {title, type, directory, {}, std::move(accept)};
#endif
}

void DesktopEditor::drawEditorFilePicker() {
#if !defined(__APPLE__) && !defined(_WIN32)
    if (!editorFilePicker_.accept) return;
    ImGui::OpenPopup("Choose file");
    ImGui::SetNextWindowSize(ImVec2(560, 420), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Choose file")) return;
    auto& picker = editorFilePicker_;
    auto folder = picker.directory;
    if (folder.empty()) folder = std::filesystem::current_path();
    ImGui::TextUnformatted(picker.title.c_str());
    ImGui::TextWrapped("%s", pathUtf8(folder).c_str());
    if (ImGui::Button("Parent folder") && folder.has_parent_path()) {
        picker.directory = folder.parent_path();
    }
    std::vector<std::filesystem::path> folders, files;
    std::error_code error;
    for (std::filesystem::directory_iterator entry(folder, error), end;
         !error && entry != end; entry.increment(error)) {
        std::error_code typeError;
        if (entry->is_directory(typeError)) folders.push_back(entry->path());
        else if (entry->is_regular_file(typeError)) {
            const auto& path = entry->path();
            if (picker.type == EditorFileType::Scene && !isSceneResourcePath(path)) continue;
            if (picker.type == EditorFileType::RealtimeEffect && path.extension() != ".vfx3d") continue;
            files.push_back(path);
        }
    }
    std::sort(folders.begin(), folders.end());
    std::sort(files.begin(), files.end());
    std::filesystem::path selected;
    ImGui::BeginChild("Files", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 2.0f));
    for (const auto& directory : folders) {
        const auto label = pathUtf8(directory.filename()) + "/";
        if (ImGui::Selectable(label.c_str())) picker.directory = directory;
    }
    for (const auto& file : files) {
        if (ImGui::Selectable(pathUtf8(file.filename()).c_str())) selected = file;
    }
    ImGui::EndChild();
    ImGui::InputTextWithHint("##path", "File path", picker.path.data(), picker.path.size());
    if (ImGui::Button("Open") && picker.path[0] != '\0') selected = folder / picker.path.data();
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancel");
    if (cancel || !selected.empty()) {
        auto accept = std::move(picker.accept);
        picker = {};
        if (!selected.empty()) accept(selected);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
#endif
}

void DesktopEditor::setSceneEditMode(bool enabled) {
    if (enabled && !sceneEditMode_) {
        sceneEditTool_ = SceneEditTool::SelectTransform;
        backend_.toolUiVisible_ = true;
#ifdef VULKCORE_HAS_EFFECT_EDITOR
        backend_.selectSceneWorkspace_ = true;
#endif
    }
    modelDrag_.reset();
    gizmo_.reset();
    sceneEditMode_ = enabled;
}

void DesktopEditor::activateTool(SceneEditTool tool) {
    if (backend_.sceneLoad_) return;
    setSceneEditMode(true);
    sceneEditTool_ = tool;
}

bool DesktopEditor::drawGameEditor() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::Begin("VulkCore Game Editor", nullptr, flags);
    ImGui::PopStyleVar(3);

#ifdef VULKCORE_HAS_EFFECT_EDITOR
    if (ImGui::BeginTabBar("Editor workspaces")) {
        const auto sceneFlags = std::exchange(backend_.selectSceneWorkspace_, false) ?
            ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
        if (ImGui::BeginTabItem("Scene", nullptr, sceneFlags)) {
            backend_.effectEditorSelected_ = false;
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Effects")) {
            backend_.effectEditorSelected_ = true;
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    if (backend_.effectEditorSelected_) {
        sceneEditorViewport_ = glm::vec4(0.0f);
        terrainViewportOwnsInput_ = false;
        const auto top = ImGui::GetCursorScreenPos();
        const auto size = ImGui::GetContentRegionAvail();
        if (!backend_.effectEditorView_) backend_.effectEditorView_ = std::make_unique<EffectEditorView>(backend_.window_);
        if (!backend_.effectEditorView_->show(top.x - viewport->Pos.x, top.y - viewport->Pos.y, size.x, size.y)) {
            ImGui::TextWrapped("Effect editor assets unavailable. Build the VulkCoreEffectEditor target.");
        }
        ImGui::End();
        return false;
    }
    if (backend_.effectEditorView_) backend_.effectEditorView_->hide();
#endif

    const auto available = ImGui::GetContentRegionAvail();
    const auto origin = ImGui::GetCursorScreenPos();
    const float margin = std::min(kPanelMargin, std::min(available.x, available.y) * 0.05f);
    const float width = std::max(1.0f, available.x - 2.0f * margin);
    const float toolbarHeight = ImGui::GetFrameHeight() + 2.0f;
    const float panelY = origin.y + toolbarHeight + 2.0f * margin;
    const bool resourcesAvailable = !resourceBrowser_.root.empty();
    const float resourceHeight = !resourcesAvailable ? 0.0f :
        (resourceBrowser_.open ? std::min(370.0f, available.y * 0.44f) : toolbarHeight + 20.0f);
    const float panelHeight = std::max(1.0f, available.y - toolbarHeight - 3.0f * margin -
        (resourcesAvailable ? resourceHeight + margin : 0.0f));
    const float left = std::min(235.0f, width * 0.24f);
    const float right = std::min(340.0f, width * 0.35f);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, kTransparent);
    ImGui::PushStyleColor(ImGuiCol_MenuBarBg, kTransparent);
    ImGui::PushStyleColor(ImGuiCol_Border, kEditorBorder);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, kEditorPopup);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, kEditorPopup);

    const auto newScene = [&] {
        session_.request(SceneChange::Create);
    };
    const auto openScene = [&] {
        openEditorFilePicker("Open Scene", EditorFileType::Scene, session_.document().path.empty() ?
            backend_.scenesDirectory_ : session_.document().path.parent_path(),
            [this](const auto& path) { queueSceneOpen(path); });
    };
    const bool canSave = session_.dirty() || !session_.document().path.empty();
    const auto saveScene = [&] {
        backend_.saveSceneResource(session_.document().path);
    };
    const bool modalOpen = ImGui::IsPopupOpen(nullptr,
        ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    const auto& io = ImGui::GetIO();
#ifdef __APPLE__
    const bool shortcut = io.KeySuper;
    constexpr const char* newSceneShortcut = "Cmd+N";
#else
    const bool shortcut = io.KeyCtrl;
    constexpr const char* newSceneShortcut = "Ctrl+N";
#endif
    if (shortcut && !io.WantTextInput && !modalOpen) {
        if (ImGui::IsKeyPressed(ImGuiKey_N, false)) newScene();
        else if (ImGui::IsKeyPressed(ImGuiKey_O, false)) openScene();
        else if (canSave && ImGui::IsKeyPressed(ImGuiKey_S, false)) saveScene();
    }

    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1.0f);
    ImGui::SetCursorScreenPos(ImVec2(origin.x + margin, origin.y + margin));
    constexpr ImGuiWindowFlags toolbarFlags = ImGuiWindowFlags_MenuBar |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    if (ImGui::BeginChild("SceneToolbar", ImVec2(width, toolbarHeight),
            ImGuiChildFlags_Borders, toolbarFlags) && ImGui::BeginMenuBar()) {
        if (ImGui::MenuItem("New Scene", newSceneShortcut)) newScene();
        if (ImGui::MenuItem("Open Scene...")) openScene();
        if (ImGui::MenuItem("Close Scene", "X", false, canSave)) queueSceneClose();
        if (ImGui::MenuItem("Save", nullptr, false, canSave)) saveScene();
        if (ImGui::MenuItem("Import Realtime Effect...")) {
            openEditorFilePicker("Select the exported .vfx3d file", EditorFileType::RealtimeEffect,
                session_.document().path.empty() ? backend_.scenesDirectory_ : session_.document().path.parent_path(),
                [this](const auto& path) { backend_.importRealtimeEffect(path); });
        }
        if (ImGui::MenuItem("Edit Mode", "F5", sceneEditMode_)) setSceneEditMode(!sceneEditMode_);
        if (sceneEditMode_ && backend_.terrainScene_ && ImGui::BeginMenu("Edit Tool")) {
            const auto tool = [&](const char* label, SceneEditTool value) {
                if (ImGui::MenuItem(label, nullptr, sceneEditTool_ == value)) activateTool(value);
            };
            tool("Locate Player", SceneEditTool::LocatePlayer);
            tool("Place SBFRES Models", SceneEditTool::PlaceModels);
            if (!backend_.terrainScene_->hasRoadLayout()) tool("Road Brush", SceneEditTool::RoadBrush);
            tool("Select / Transform", SceneEditTool::SelectTransform);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Tools")) {
#ifdef _WIN32
            if (ImGui::MenuItem("Effect Editor (Browser)...") && !launchEffectEditor()) {
                backend_.sceneStatusFailed_ = true;
                backend_.sceneStatus_ = "Could not open tools/vfx-studio/start.cmd.";
            }
#endif
            if (ImGui::MenuItem("Capture screenshot", "F12")) backend_.screenshotFromToolbar_ = true;
            if (ImGui::MenuItem("Hide editor", "F3")) {
                backend_.toolUiVisible_ = false;
                sceneEditMode_ = false;
            }
            if (backend_.playerController_.active() && ImGui::MenuItem("Debug flight", "F2",
                backend_.playerController_.debugModeEnabled())) {
                backend_.playerController_.setDebugModeEnabled(!backend_.playerController_.debugModeEnabled());
            }
            if (backend_.terrainScene_ && backend_.playerController_.active()) {
                ImGui::MenuItem("Mini Map", "M", &backend_.miniMapVisible_);
            }
            if (backend_.terrainScene_ && ImGui::MenuItem("Terrain frustum culling", nullptr,
                backend_.terrainFrustumCullingEnabled_)) {
                backend_.terrainFrustumCullingEnabled_ = !backend_.terrainFrustumCullingEnabled_;
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        const std::string sceneName = session_.document().path.empty()
            ? (session_.dirty() ? "Untitled" : "Drop a .scene file to open")
            : pathUtf8(session_.document().path.filename());
        const std::string title = sceneName + (session_.dirty() ? " *" : "");
        ImGui::TextDisabled("%s", title.c_str());
        ImGui::EndMenuBar();
    }

    ImGui::EndChild();

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 10));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(7, 7));
    const bool acceptModelDrop = resourcesAvailable && !modalOpen &&
        session_.pending() == SceneChange::None;
    ImGui::SetCursorScreenPos(ImVec2(origin.x + margin, panelY));
    if (ImGui::BeginChild("Outliner", ImVec2(left, panelHeight), ImGuiChildFlags_Borders)) drawGameOutliner();
    ImGui::EndChild();
    if (acceptModelDrop && ImGui::BeginDragDropTarget()) {
        acceptSceneModelDrop();
        ImGui::EndDragDropTarget();
    }
    const ImRect sceneViewport(ImVec2(origin.x + margin + left, panelY),
        ImVec2(origin.x + margin + width - right, panelY + panelHeight));
    sceneEditorViewport_ = {sceneViewport.Min.x, sceneViewport.Min.y, sceneViewport.Max.x, sceneViewport.Max.y};
    if (acceptModelDrop && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
        ImGui::BeginDragDropTargetCustom(sceneViewport, ImGui::GetID("##SceneViewport"))) {
        acceptSceneModelDrop();
        ImGui::EndDragDropTarget();
    }
    bool terrainViewportHovered = false;
    terrainViewportOwnsInput_ = false;
    if (backend_.terrainEditorActive() && sceneViewport.GetWidth() > 0.0f) {
        // Capture the press before ImGui treats it as a click on the window background.
        ImGui::SetCursorScreenPos(sceneViewport.Min);
        ImGui::InvisibleButton("##TerrainViewport", sceneViewport.GetSize());
        terrainViewportOwnsInput_ = ImGui::IsItemActive();
        terrainViewportHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride);
    }
    ImGui::SetCursorScreenPos(ImVec2(origin.x + margin + width - right, panelY));
    if (ImGui::BeginChild("Inspector", ImVec2(right, panelHeight), ImGuiChildFlags_Borders)) drawGameInspector();
    ImGui::EndChild();
    if (resourcesAvailable) {
        ImGui::SetCursorScreenPos(ImVec2(origin.x + margin, origin.y + available.y - margin - resourceHeight));
        if (ImGui::BeginChild("Resource Manager", ImVec2(width, resourceHeight),
                ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            drawResourceBrowser();
        }
        ImGui::EndChild();
    }
    ImGui::PopStyleVar(3);

    if (session_.needsConfirmation()) {
        ImGui::OpenPopup("Unsaved scene changes");
    }
    if (ImGui::BeginPopupModal("Unsaved scene changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("The current scene has unsaved changes.");
        const char* saveLabel = "Save and open";
        if (session_.pending() == SceneChange::Create) saveLabel = "Save and create";
        if (backend_.hasPendingSceneClose()) saveLabel = "Save and close";
        if (ImGui::Button(saveLabel)) {
            saveScene();
            if (!session_.dirty()) ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard changes")) {
            session_.confirmDiscard();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            session_.request(SceneChange::None);
            ImGui::CloseCurrentPopup();
        }
        if (backend_.sceneStatusFailed_) {
            ImGui::PushStyleColor(ImGuiCol_Text, kEditorFailure);
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 360.0f);
            ImGui::TextUnformatted(backend_.sceneStatus_.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }
        ImGui::EndPopup();
    }
    drawEditorFilePicker();
    drawEditorShaderDialog();
    // The root covers the game. Hovering a child or a popup belongs to the editor.
    const bool hovered = ImGui::IsWindowHovered(modelDrag_ || backend_.cameraOrbitDragging_
        ? ImGuiHoveredFlags_AllowWhenBlockedByActiveItem : 0);
    ImGui::PopStyleColor(5);
    ImGui::End();
    const bool miniMapHovered = backend_.drawMiniMap({sceneViewport.Min.x, sceneViewport.Min.y},
        {sceneViewport.GetWidth(), sceneViewport.GetHeight()});
    if (backend_.terrainEditorActive()) return terrainViewportHovered && !miniMapHovered;
    if (sceneEditMode_ && hovered && !miniMapHovered && sceneViewport.Contains(io.MousePos) &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemActive() &&
        !ImGui::GetDragDropPayload() && !modalOpen && !io.KeyMods && !io.WantTextInput &&
        session_.pending() == SceneChange::None && !pendingSceneNodeRemoval_ && beginModelDrag()) {
        // Neither orbit controller should latch onto this press.
        return false;
    }
    return hovered && !miniMapHovered;
}

bool DesktopEditor::beginModelDrag() {
    if (!backend_.playerAimClip_) return false;
    const auto mouse = ImGui::GetIO().MousePos;
    if (gizmo_ && selectedNode_ == gizmo_->model) {
        const int axis = gizmo_->hit({mouse.x, mouse.y});
        if (axis >= 0) {
            modelDrag_ = ModelDrag{gizmo_->model, {mouse.x, mouse.y, 0}, {}, axis,
                gizmo_->directions[axis] / gizmo_->pixelsPerUnit[axis]};
            return true;
        }
    }
    const auto& clip = *backend_.playerAimClip_;
    const auto ray = screenAimRay(clip, {mouse.x, mouse.y});
    if (!ray) return false;
    float limit = std::numeric_limits<float>::max();
    if (backend_.terrainScene_) {
        if (const auto ground = backend_.terrainHitAtMouse(clip)) limit = glm::distance(ray->origin, *ground);
    }
    const auto hit = pickModel(session_.document(), ray->origin, ray->direction, limit,
        [&](auto id) { return backend_.isSceneNodeRenderEnabled(id); },
        [&](auto id) { return backend_.transformForSceneNode(id); });
    if (!hit) return false;
    const auto ref = session_.document().reference(hit->root);
    if (!select(session_, ref)) return false;
    glm::vec3 normal = backend_.terrainScene_ ? glm::vec3(0, 1, 0) :
        (backend_.authoredView_.enabled ? backend_.authoredView_.up : kDefaultSceneUp);
    // A horizontal plane is unstable when viewed edge-on.
    if (std::abs(glm::dot(normal, ray->direction)) < 0.12f) normal = backend_.cameraForward_;
    modelDrag_ = ModelDrag{ref, hit->point, normal};
    return true;
}

bool DesktopEditor::movePlayerSpawn(const glm::vec2& position) {
    if (!backend_.terrainScene_ || !backend_.playerController_.moveSpawn(*backend_.terrainScene_, *backend_.physicsWorld_, position)) return false;
    backend_.playerSpawnPosition_ = backend_.playerController_.spawnPosition();
    session_.changed();
    return true;
}

glm::vec3 DesktopEditor::updateGameEditorSelection(float deltaSeconds, bool viewportHovered) {
    const auto& io = ImGui::GetIO();
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
        (modelDrag_ && modelDrag_->model != selectedNode_)) modelDrag_.reset();
    if (!sceneEditMode_ || backend_.terrainEditorActive() ||
        session_.pending() != SceneChange::None || pendingSceneNodeRemoval_ ||
        io.KeyMods != 0 || io.WantTextInput || (!modelDrag_ && ImGui::IsAnyItemActive()) || ImGui::GetDragDropPayload() ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        modelDrag_.reset();
        return glm::vec3(0.0f);
    }

    const auto* selected = selection();
    const auto id = selected ? selected->nodeId : 0;
    const bool terrain = id >= kTerrainSceneNodeId && id < kPlayerSceneNodeId;
    const bool grass = id == kGrassSceneNodeId || grassLodForLayer(id - kGrassLodNodeBase).has_value();
    if (terrain || grass || id == kTerrainRoadSceneNodeId || id == kTornadoPreviewNodeId ||
        (selected == &session_.document().mesh.hierarchy && selected->name == "Scene")) selected = nullptr;

    const ImRect viewport({sceneEditorViewport_.x, sceneEditorViewport_.y},
        {sceneEditorViewport_.z, sceneEditorViewport_.w});
    const bool overScene = viewportHovered && viewport.Contains(io.MousePos);
    if (!selected && !overScene) return glm::vec3(0);
    if (!selected && io.MouseWheel != 0.0f) {
        const auto offset = backend_.cameraPosition_ - backend_.cameraTarget_;
        const float distance = glm::length(offset);
        const float minimum = backend_.playerController_.active() ?
            std::max(0.00002f, backend_.modelScale_ * 0.1f) : 0.055f;
        if (distance > 0) {
            const float zoom = std::clamp(distance * std::exp(-0.12f * io.MouseWheel), minimum, 95.f);
            backend_.cameraPosition_ = backend_.cameraTarget_ + offset * (zoom / distance);
        }
    }
    if (selected && overScene && io.MouseWheel != 0.0f) {
        const auto& node = *selected;
        const float scale = std::clamp(node.transformScaleFactor * std::exp(0.12f * io.MouseWheel),
            kMinimumModelScaleFactor,
            node.objectType == SceneObjectType::RealtimeEffect ? kMaximumRealtimeEffectScale : kMaximumModelScaleFactor);
        if (scale != node.transformScaleFactor) {
            session_.editNode(*selectedNode_, [scale](ModelNode& target) {
                target.transformScaleFactor = scale;
                return true;
            });
        }
    }

    const auto move = [&](glm::vec3 movement) {
        if (!selected) {
            backend_.cameraPosition_ += movement;
            backend_.cameraTarget_ += movement;
        } else if (selected->objectType == SceneObjectType::Player && backend_.playerController_.active()) {
            const auto dest = backend_.playerController_.position() + movement / backend_.modelScale_;
            movePlayerSpawn({dest.x, dest.z});
        } else if (selected->objectType == SceneObjectType::RealtimeEffect ||
                   selected->objectType == SceneObjectType::ParticleSystem) {
            session_.editNode(*selectedNode_, [&](ModelNode& target) {
                target.transformTranslation += movement / backend_.modelScale_;
                return true;
            });
        } else return movement;
        return glm::vec3(0);
    };
    if (selected && modelDrag_ && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        if (!overScene || !backend_.playerAimClip_) return glm::vec3(0);
        if (modelDrag_->axis >= 0) {
            const glm::vec3 mouse(io.MousePos.x, io.MousePos.y, 0);
            const glm::vec2 delta(mouse - std::exchange(modelDrag_->point, mouse));
            glm::vec3 displacement(0);
            displacement[modelDrag_->axis] = glm::dot(delta, modelDrag_->screenStep);
            return move(displacement * backend_.modelScale_);
        }
        const auto ray = screenAimRay(*backend_.playerAimClip_, {io.MousePos.x, io.MousePos.y});
        if (!ray) return glm::vec3(0);
        const auto point = dragPoint(ray->origin, ray->direction, modelDrag_->point, modelDrag_->normal);
        if (!point) return glm::vec3(0);
        const auto delta = *point - std::exchange(modelDrag_->point, *point);
        return move(delta * backend_.modelScale_);
    }
    const auto axis = [](ImGuiKey positive, ImGuiKey negative) {
        return static_cast<float>(ImGui::IsKeyDown(positive)) - static_cast<float>(ImGui::IsKeyDown(negative));
    };
    const glm::vec2 input(axis(ImGuiKey_D, ImGuiKey_A), axis(ImGuiKey_W, ImGuiKey_S));
    if (input == glm::vec2(0.0f) || deltaSeconds <= 0.0f) return glm::vec3(0.0f);

    const glm::vec3 up = backend_.authoredView_.enabled ? backend_.authoredView_.up :
        (backend_.playerController_.active() ? glm::vec3(0.0f, 1.0f, 0.0f) : kDefaultSceneUp);
    glm::vec3 forward = backend_.cameraForward_ - up * glm::dot(backend_.cameraForward_, up);
    if (glm::length(forward) < 0.0001f) {
        forward = glm::cross(up, backend_.cameraRight_);
    }
    forward = glm::normalize(forward);
    const glm::vec3 right = glm::cross(forward, up);
    // Scale speed with the viewing distance so it feels similar across scene sizes.
    const float speed = glm::length(backend_.cameraTarget_ - backend_.cameraPosition_) * 0.85f;
    const glm::vec3 movement = glm::normalize(right * input.x + forward * input.y) * speed * deltaSeconds;

    return move(movement);
}

int DesktopEditor::MoveGizmo::hit(glm::vec2 mouse) const {
    const auto offset = mouse - origin;
    int closest = -1;
    float best = 10.f;
    for (int i = 0; i < 3; ++i) {
        const float along = glm::dot(offset, directions[i]);
        if (along < 10.f || along > 100.f) continue;
        const float distance = glm::length(offset - directions[i] * along);
        if (distance < best) {
            closest = i;
            best = distance;
        }
    }
    return closest;
}

void DesktopEditor::drawMoveGizmo(const glm::mat4& clipFromScene, glm::vec3 center) {
    const glm::vec4 clip = clipFromScene * glm::vec4(center, 1);
    if (clip.w <= 0 || clip.z < 0 || clip.z > clip.w) return;
    const auto* viewport = ImGui::GetMainViewport();
    const glm::vec2 halfSize(viewport->Size.x * .5f, viewport->Size.y * .5f);
    const glm::vec2 ndc = glm::vec2(clip) / clip.w;
    MoveGizmo g{*selectedNode_, glm::vec2(viewport->Pos.x, viewport->Pos.y) + (ndc + 1.f) * halfSize};
    float largest = 0;
    for (int i = 0; i < 3; ++i) {
        // Differentiate the perspective divide at the pivot, in pixels per scene unit.
        const auto column = clipFromScene[i];
        const auto step = halfSize * (glm::vec2(column) - ndc * column.w) / clip.w;
        largest = std::max(largest, g.pixelsPerUnit[i] = glm::length(step));
        if (g.pixelsPerUnit[i] > 0) g.directions[i] = step / g.pixelsPerUnit[i];
    }
    if (!(largest > 0)) return;
    // Give an end-on axis a reachable diagonal handle and separate overlapping arrows.
    for (int i = 0; i < 3; ++i) {
        const int a = (i + 1) % 3, b = (i + 2) % 3;
        if (g.pixelsPerUnit[i] < largest * .08f) {
            g.directions[i] = -glm::normalize(g.directions[a] + g.directions[b]);
            g.pixelsPerUnit[i] = largest;
        }
    }
    for (int i = 0; i < 3; ++i) {
        auto& dir = g.directions[i];
        for (int j = 0; j < i; ++j) {
            if (glm::dot(dir, g.directions[j]) > .94f)
                dir = glm::normalize(dir + .55f * glm::vec2(-dir.y, dir.x));
        }
        g.pixelsPerUnit[i] = std::max(g.pixelsPerUnit[i], largest * .25f);
    }
    gizmo_ = g;
    const auto mouse = ImGui::GetIO().MousePos;
    const int active = modelDrag_ ? modelDrag_->axis : g.hit({mouse.x, mouse.y});
    constexpr ImU32 colors[] = {IM_COL32(255, 79, 73, 255), IM_COL32(72, 234, 124, 255),
        IM_COL32(68, 159, 255, 255)};
    constexpr ImU32 dark = IM_COL32(12, 18, 27, 220);
    auto* draw = ImGui::GetBackgroundDrawList();
    const auto at = [](glm::vec2 p) { return ImVec2(p.x, p.y); };
    for (int i = 0; i < 3; ++i) {
        const auto d = g.directions[i];
        const auto side = glm::vec2(-d.y, d.x);
        const auto color = i == active ? IM_COL32(255, 221, 68, 255) : colors[i];
        const auto base = g.origin + d * 64.f;
        const auto label = g.origin + d * 91.f;
        draw->AddLine(at(g.origin), at(base), dark, 6.f);
        draw->AddLine(at(g.origin), at(base), color, i == active ? 4.f : 3.f);
        draw->AddTriangleFilled(at(base + d * 15.f), at(base + side * 7.f), at(base - side * 7.f), color);
        draw->AddCircleFilled(at(label), 10.f, dark);
        const char text[] = {static_cast<char>('X' + i), 0};
        const auto size = ImGui::CalcTextSize(text);
        draw->AddText(at(label - glm::vec2(size.x, size.y) * .5f), color, text);
    }
    draw->AddCircleFilled(at(g.origin), 5.f, dark);
    draw->AddCircleFilled(at(g.origin), 3.f, IM_COL32_WHITE);
}

void DesktopEditor::drawGameSelectionOutline(const glm::mat4& clipFromScene) {
    gizmo_.reset();
    if (!sceneEditMode_ || editorSelection_ != EditorSelection::Node || !selection()) return;
    const auto& node = *selection();
    if (!backend_.isSceneNodeRenderEnabled(node.nodeId)) return;

    glm::vec3 minimum = node.boundsMinimum;
    glm::vec3 maximum = node.boundsMaximum;
    glm::mat4 transform = backend_.transformForSceneNode(node.nodeId);
    if (editorPart_ && *editorPart_ < session_.document().mesh.parts.size()) {
        const auto& part = session_.document().mesh.parts[*editorPart_];
        if (part.indexCount > 0) {
            minimum = glm::vec3(std::numeric_limits<float>::max());
            maximum = -minimum;
            for (std::size_t i = part.firstIndex, end = i + part.indexCount; i < end; ++i) {
                const auto& position = session_.document().mesh.vertices[session_.document().mesh.indices[i]].position;
                minimum = glm::min(minimum, position);
                maximum = glm::max(maximum, position);
            }
        } else if (!node.hasBounds) {
            return;
        }
    } else if (node.objectType == SceneObjectType::ParticleSystem) {
        const auto system = backend_.particleSystems_.find(node.nodeId);
        if (system == backend_.particleSystems_.end()) return;
        const auto& settings = system->second.settings();
        const float radius = std::max({settings.startSize, settings.shapeRadius, 0.01f});
        minimum = settings.position - glm::vec3(radius);
        maximum = settings.position + glm::vec3(radius);
        for (const auto& vertex : system->second.vertices()) {
            minimum = glm::min(minimum, vertex.position);
            maximum = glm::max(maximum, vertex.position);
        }
        transform = backend_.particleObjectTransform(node);
    } else if (!node.hasBounds) {
        return;
    }

    const glm::mat4 clipFromNode = clipFromScene * transform;
    const std::array<glm::vec4, 8> corners = {{
        clipFromNode * glm::vec4(minimum.x, minimum.y, minimum.z, 1.0f),
        clipFromNode * glm::vec4(maximum.x, minimum.y, minimum.z, 1.0f),
        clipFromNode * glm::vec4(maximum.x, maximum.y, minimum.z, 1.0f),
        clipFromNode * glm::vec4(minimum.x, maximum.y, minimum.z, 1.0f),
        clipFromNode * glm::vec4(minimum.x, minimum.y, maximum.z, 1.0f),
        clipFromNode * glm::vec4(maximum.x, minimum.y, maximum.z, 1.0f),
        clipFromNode * glm::vec4(maximum.x, maximum.y, maximum.z, 1.0f),
        clipFromNode * glm::vec4(minimum.x, maximum.y, maximum.z, 1.0f)
    }};
    const auto* viewport = ImGui::GetMainViewport();
    const auto screenPoint = [viewport](const glm::vec4& point) {
        const glm::vec2 ndc = glm::vec2(point) / point.w;
        return ImVec2(viewport->Pos.x + (0.5f * ndc.x + 0.5f) * viewport->Size.x,
            viewport->Pos.y + (0.5f * ndc.y + 0.5f) * viewport->Size.y);
    };
    // Clip each edge in homogeneous Vulkan clip space before dividing by w.
    constexpr std::array<glm::vec4, 6> planes = {{
        {1, 0, 0, 1}, {-1, 0, 0, 1}, {0, 1, 0, 1}, {0, -1, 0, 1}, {0, 0, 1, 0}, {0, 0, -1, 1}
    }};
    auto* drawList = ImGui::GetBackgroundDrawList();
    drawList->PushClipRect(ImVec2(sceneEditorViewport_.x, sceneEditorViewport_.y),
        ImVec2(sceneEditorViewport_.z, sceneEditorViewport_.w), true);
    const auto line = [&](const glm::vec4& start, const glm::vec4& end, ImU32 color, float width) {
        float first = 0.0f;
        float last = 1.0f;
        for (const auto& plane : planes) {
            const float a = glm::dot(plane, start);
            const float b = glm::dot(plane, end);
            if (a < 0.0f && b < 0.0f) {
                first = 1.0f;
                last = 0.0f;
                break;
            }
            if (a < 0.0f) first = std::max(first, a / (a - b));
            else if (b < 0.0f) last = std::min(last, a / (a - b));
        }
        if (first >= last) return;
        const glm::vec4 clippedStart = glm::mix(start, end, first);
        const glm::vec4 clippedEnd = glm::mix(start, end, last);
        if (clippedStart.w > 0.0f && clippedEnd.w > 0.0f) {
            drawList->AddLine(screenPoint(clippedStart), screenPoint(clippedEnd), color, width);
        }
    };
    const auto* model = backend_.sceneModelResourceForNode(node);
    std::vector<glm::vec3> lines;
    if (showCollider_ && model && !model->playerModel && backend_.physicsWorld_) {
        const auto id = model->rootNodeId;
        const auto config = session_.collider(id);
        const auto* root = session_.node(id);
        if (root && config.type == ColliderType::Character) {
            // Character simulation is suspended while editing.
            const auto t = backend_.transformForSceneNode(id);
            const auto half = (root->boundsMaximum - root->boundsMinimum) * 0.5f;
            glm::vec3 foot(t * glm::vec4(root->boundsMinimum + half, 1));
            foot.y -= glm::dot(glm::abs(glm::vec3(t[0].y, t[1].y, t[2].y)), half);
            const float scale = glm::length(glm::vec3(t[1]));
            PhysicsWorld::appendCapsuleLines(foot, config.capsule.height * scale, config.capsule.radius * scale, lines);
        } else if (root && config.type != ColliderType::None) {
            const auto collect = [&](auto& self, const ModelNode& part) -> void {
                backend_.physicsWorld_->appendColliderLines(part.nodeId, lines);
                for (const auto& child : part.children) self(self, child);
            };
            collect(collect, *root);
        }
    }
    if (lines.empty()) {
        for (std::size_t edge = 0; edge < kBoundingBoxEdges.size(); edge += 2) {
            line(corners[kBoundingBoxEdges[edge]], corners[kBoundingBoxEdges[edge + 1]], IM_COL32(255, 209, 65, 255), 2.5f);
        }
    } else {
        for (std::size_t i = 0; i < lines.size(); i += 2) {
            line(clipFromScene * glm::vec4(lines[i], 1), clipFromScene * glm::vec4(lines[i + 1], 1),
                 IM_COL32(45, 255, 94, 235), 1.5f);
        }
    }
    if (model) {
        drawMoveGizmo(clipFromScene, glm::vec3(transform * glm::vec4((minimum + maximum) * 0.5f, 1)));
    }
    drawList->PopClipRect();
}

bool DesktopEditor::editorDeletePressed() const {
    const auto& io = ImGui::GetIO();
    if (io.KeyMods != 0 || io.WantTextInput || ImGui::IsAnyItemActive() || ImGui::GetDragDropPayload() ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        return false;
    }
#ifdef __APPLE__
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) return true;
#endif
    return ImGui::IsKeyPressed(ImGuiKey_Delete, false);
}

void DesktopEditor::drawGameOutliner() {
    ImGui::SeparatorText("Scene");
    if (sceneEditMode_ && !backend_.terrainEditorActive()) {
        ImGui::TextDisabled(selection() ? "Drag axis / Wheel scale" : "WASD move / Wheel zoom");
        ImGui::TextDisabled("Drag empty space to orbit");
    }
    const auto select = [&](const char* label, EditorSelection kind) {
        if (ImGui::Selectable(label, editorSelection_ == kind)) {
            clearSelection(kind);
        }
    };
    select("Environment", EditorSelection::Environment);
    if (!session_.document().path.empty()) select("Skybox", EditorSelection::Skybox);
    if (backend_.playerController_.active()) select("Player Settings", EditorSelection::PlayerSettings);

    const auto selectNode = [&](const ModelNode& node, std::optional<std::uint32_t> part = std::nullopt) {
        EditorSession::select(session_, session_.document().reference(node.nodeId), part);
    };
    const auto drawRoot = [&](const auto& self, const ModelNode& root) -> void {
        if (session_.document().removed.contains(root.nodeId) || root.name.empty() ||
            (root.children.empty() && root.meshPartIndices.empty() &&
                root.objectType != SceneObjectType::ParticleSystem &&
                root.objectType != SceneObjectType::RealtimeEffect)) return;
        ImGui::PushID(static_cast<int>(root.nodeId));
        const bool sceneRoot = &root == &session_.document().mesh.hierarchy && root.name == "Scene";
        const bool grass = root.nodeId == kGrassSceneNodeId;
        const bool expand = grass || !root.children.empty() || !root.meshPartIndices.empty();
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow;
        if (!expand) flags |= ImGuiTreeNodeFlags_Leaf;
        if (editorSelection_ == EditorSelection::Node && selectedNode_ == session_.document().reference(root.nodeId) && !editorPart_) {
            flags |= ImGuiTreeNodeFlags_Selected;
        }
        const auto* resource = backend_.sceneModelResourceForNode(root);
        const auto name = resource && resource->rootNodeId == root.nodeId && !resource->playerModel
            ? resource->path.stem().u8string() : std::u8string{};
        if (sceneRoot) flags |= ImGuiTreeNodeFlags_DefaultOpen;
        const bool open = ImGui::TreeNodeEx("##object", flags, "%s",
            name.empty() ? root.name.c_str() : reinterpret_cast<const char*>(name.c_str()));
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) selectNode(root);
        if (open && sceneRoot) {
            for (auto& object : root.children) self(self, object);
            ImGui::TreePop();
        } else if (open) {
            // Flatten deep authoring hierarchies into mesh rows. Every mesh remains reachable.
            const auto drawParts = [&](const auto& self, const ModelNode& node) -> void {
                for (const auto part : node.meshPartIndices) {
                    if (part >= session_.document().mesh.parts.size() || session_.document().removed.contains(node.nodeId)) continue;
                    ImGui::PushID(static_cast<int>(part));
                    std::string label = node.name.empty() ? "Mesh" : node.name;
                    if (node.meshPartIndices.size() > 1) {
                        const auto index = backend_.materialIndexForPart(session_.document().mesh.parts[part]);
                        if (index < session_.document().mesh.materials.size()) label += " / " + session_.document().mesh.materials[index].name;
                    }
                    if (ImGui::Selectable(label.c_str(), editorPart_ == part)) selectNode(node, part);
                    ImGui::PopID();
                }
                for (auto& child : node.children) self(self, child);
            };
            drawParts(drawParts, root);
            if (grass) select("Grass Ground Material", EditorSelection::GrassGround);
            ImGui::TreePop();
        }
        ImGui::PopID();
    };
    drawRoot(drawRoot, session_.document().mesh.hierarchy);
    for (auto& object : session_.document().mesh.additionalNodes) drawRoot(drawRoot, object);

    if (session_.pending() == SceneChange::None && ImGui::IsWindowFocused() &&
        editorSelection_ == EditorSelection::Node && selection() && editorDeletePressed()) {
        const auto id = selection()->nodeId;
        if (selection() == &session_.document().mesh.hierarchy) {
            backend_.sceneStatusFailed_ = true;
            backend_.sceneStatus_ = "Select an object inside the scene group to remove it.";
        } else if (id >= kTerrainSceneNodeId && id < kPlayerSceneNodeId) {
            backend_.sceneStatusFailed_ = true;
            backend_.sceneStatus_ = "The terrain and its chunks are managed by the physics world.";
        } else if (id == kTerrainRoadSceneNodeId) {
            backend_.sceneStatusFailed_ = true;
            backend_.sceneStatus_ = "Edit the terrain_road_layout or terrain_road_path records to remove the road.";
        } else {
            queueRemoval();
        }
    }
}

void DesktopEditor::drawEditorTexture(const char* label, const std::filesystem::path& path,
                                 const std::filesystem::path& defaultPath,
                                 std::function<void(const std::filesystem::path&)> accept) {
    ImGui::PushID(label);
    ImGui::TextUnformatted(label);
    const auto& displayedPath = path.empty() ? defaultPath : path;
    ImGui::TextWrapped("%s", displayedPath.empty() ? "Procedural" : pathUtf8(displayedPath.filename()).c_str());
    if (!displayedPath.empty()) ImGui::SetItemTooltip("%s", pathUtf8(displayedPath).c_str());
    const auto apply = [this, accept = std::move(accept)](const std::filesystem::path& selected) {
        try {
            accept(normalizedPath(selected));
            session_.changed();
            backend_.sceneStatusFailed_ = false;
            backend_.sceneStatus_.clear();
        } catch (const std::exception& error) {
            backend_.sceneStatusFailed_ = true;
            backend_.sceneStatus_ = error.what();
        }
    };
    if (ImGui::Button("Replace...")) openEditorFilePicker(label, EditorFileType::Images,
        displayedPath.empty() ? backend_.assetsDirectory_ : displayedPath.parent_path(), apply);
    if (!path.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Reset")) apply({});
    }
    ImGui::PopID();
}

void DesktopEditor::changeEditorMaterialTexture(std::uint32_t index, const std::filesystem::path& path) {
    if (!path.empty()) {
        // Decode before changing the material so unreadable files leave the current texture intact.
        const Texture candidate(*backend_.gpu_.frames.context_, path);
    }
    session_.editMaterial(index, [&](MaterialData& material) {
        material.texturePath = path;
        material.embeddedTexture = {};
        material.userModified = true;
        return true;
    });
    backend_.rebuildMaterialResources();
}

void DesktopEditor::drawEditorMaterial(std::uint32_t index, std::string_view family) {
    if (index >= session_.document().mesh.materials.size()) return;
    ImGui::PushID(static_cast<int>(index));
    session_.editMaterial(index, [&](MaterialData& material) {
        bool modified = false;
        ImGui::SeparatorText("Graphics Pipeline");
        for (const auto stage : {ShaderStage::Vertex, ShaderStage::TessellationControl,
                ShaderStage::TessellationEvaluation, ShaderStage::Geometry, ShaderStage::Fragment}) {
            const auto& configured = material.shaderConfiguration.shader(stage);
            if (!configured.empty() || stage == ShaderStage::Vertex || stage == ShaderStage::Fragment) {
                drawEditorShader(stage, configured.empty() ? defaultShaderForStage(stage) : configured,
                    family, index);
            }
        }
        ImGui::SeparatorText("Material");
        if (family == "mesh" || family == "tornado" || family == "sun") {
            drawMaterialControls(material, static_cast<std::int32_t>(index), modified);
            if (material.customParameters && ImGui::CollapsingHeader("Shader Parameters")) {
                bool changed = ImGui::DragFloat4("Parameters 0", &material.shaderParameters0.x, 0.01f);
                changed |= ImGui::DragFloat4("Parameters 1", &material.shaderParameters1.x, 0.01f);
                if (changed) {
                    material.userModified = true;
                    modified = true;
                }
            }
        } else {
            bool changed = ImGui::ColorEdit4("Tint", &material.baseColor.x, ImGuiColorEditFlags_NoInputs);
            if (family == "water") {
                auto& water = material.waterShaderSettings;
                changed |= ImGui::SliderFloat("Opacity", &material.opacity, 0.0f, 1.0f);
                changed |= ImGui::DragFloat2("Flow direction", &water.flowDirection.x, 0.01f, -1.0f, 1.0f);
                changed |= ImGui::SliderFloat("Flow speed", &water.flowSpeed, 0.0f, 4.0f);
                changed |= ImGui::SliderFloat("Flow strength", &water.flowStrength, 0.0f, 4.0f);
                changed |= ImGui::SliderFloat("Turbulence", &water.flowTurbulence, 0.0f, 1.0f);
                changed |= ImGui::SliderFloat("Wave scale", &water.waveScale, 0.1f, 8.0f);
                changed |= ImGui::SliderFloat("Wave height", &water.waveHeight, 0.0f, 0.2f, "%.3f");
                drawEditorTexture("Flow texture", material.texturePath, {},
                    [this, index](const auto& path) { changeEditorMaterialTexture(index, path); });
                drawEditorTexture("Normal texture", material.normalTexturePath, {},
                    [this, index](const auto& path) {
                        if (!path.empty()) {
                            const Texture candidate(*backend_.gpu_.frames.context_, path);
                        }
                        session_.editMaterial(index, [&](MaterialData& edited) {
                            edited.normalTexturePath = path;
                            edited.embeddedNormalTexture = {};
                            edited.userModified = true;
                            return true;
                        });
                        backend_.rebuildMaterialResources();
                    });
            }
            if (changed) {
                material.userModified = true;
                modified = true;
            }
            if (family == "grass") {
                drawEditorTexture("Blade / card texture", material.texturePath, {},
                    [this, index](const auto& path) { changeEditorMaterialTexture(index, path); });
            }
        }
        return modified;
    });
    ImGui::PopID();
}

void DesktopEditor::drawEquipment(std::uint32_t owner) {
    const auto& doc = session_.document();
    std::vector<std::string_view> slots;
    for (const auto& a : doc.attachments) {
        if (a.owner == owner && std::find(slots.begin(), slots.end(), a.bone) == slots.end()) {
            slots.push_back(a.bone);
        }
    }
    if (slots.empty() || !ImGui::CollapsingHeader("Equipment", ImGuiTreeNodeFlags_DefaultOpen)) return;
    const auto label = [&](std::uint32_t id) -> std::string {
        for (const auto& model : doc.models) {
            if (model.rootNodeId == id) return pathUtf8(model.path.stem());
        }
        return "Missing model";
    };
    for (const auto bone : slots) {
        std::uint32_t current = 0;
        for (const auto& a : doc.attachments) {
            if (a.owner == owner && a.bone == bone && a.equipped) current = a.model;
        }
        if (!ImGui::BeginCombo(bone.data(), current ? label(current).c_str() : "None")) continue;
        if (ImGui::Selectable("None", !current)) session_.equip(doc.reference(owner), bone, 0);
        for (const auto& a : doc.attachments) {
            if (a.owner != owner || a.bone != bone) continue;
            ImGui::PushID(static_cast<int>(a.model));
            ImGui::BeginDisabled(!session_.node(a.model));
            if (ImGui::Selectable(label(a.model).c_str(), a.equipped)) {
                session_.equip(doc.reference(owner), bone, a.model);
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
}

void DesktopEditor::drawEnemyPatrol(const ModelNode& modelRoot) {
    auto entry = session_.document().patrols.find(modelRoot.nodeId);
    if (entry == session_.document().patrols.end()) {
        if (ImGui::Button("Add Patrol")) {
            session_.setPatrol(session_.document().reference(modelRoot.nodeId), {});
        }
        return;
    }
    if (!ImGui::CollapsingHeader("Enemy Patrol", ImGuiTreeNodeFlags_DefaultOpen)) return;

    auto patrol = entry->second;
    bool modified = false;
    constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
    modified |= ImGui::Checkbox("Patrol Enabled", &patrol.enabled);
    if (patrol.plantsMushrooms) {
        ImGui::TextWrapped("Random routes near player spawn. Plants a mushroom every 120 seconds.");
    } else {
        ImGui::TextUnformatted("Waypoint offset X/Z (m, 0/0 for camp)");
        ImGui::SetNextItemWidth(-1.0f);
        modified |= ImGui::DragFloat2("##Waypoint offset X/Z", &patrol.offset.x, 0.1f, -500.0f, 500.0f, "%.1f", clamp);
    }
    modified |= ImGui::DragFloat("Walk speed", &patrol.speed, 0.05f, 0.1f, 20.0f, "%.2f m/s", clamp);
    modified |= ImGui::DragFloat("Endpoint wait", &patrol.wait, 0.1f, 0.0f, 30.0f, "%.1f s", clamp);
    modified |= ImGui::DragFloat("Facing offset", &patrol.facingOffsetDegrees, 1.0f, -180.0f, 180.0f, "%.0f deg", clamp);

    if (auto* animation = session_.animation(modelRoot.nodeId, false)) {
        const auto selectClip = [&](const char* label, std::string& selection, bool walking) {
            const auto clip = patrolAnimationClip(session_.document().mesh, *animation, selection, walking);
            const auto* preview = clip ? session_.document().mesh.skeletalAnimations[animation->animationStart + *clip].name.c_str()
                : (selection == "-" ? "Bind pose" : "Auto");
            if (!ImGui::BeginCombo(label, preview)) return;
            if (ImGui::Selectable("Auto", selection.empty())) {
                selection.clear();
                modified = true;
            }
            if (ImGui::Selectable("Bind pose", selection == "-")) {
                selection = "-";
                modified = true;
            }
            for (std::uint32_t i = 0; i < animation->animationCount; ++i) {
                const auto& name = session_.document().mesh.skeletalAnimations[animation->animationStart + i].name;
                if (name.empty()) continue;
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(name.c_str(), selection == name)) {
                    selection = name;
                    modified = true;
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        };
        selectClip("Walking clip", patrol.walkClip, true);
        selectClip("Waiting clip", patrol.idleClip, false);
    }
    if (modified) session_.setPatrol(session_.document().reference(modelRoot.nodeId), std::move(patrol));
}

void DesktopEditor::drawGameInspector() {
    if (backend_.terrainEditorActive()) {
        if (sceneEditTool_ == SceneEditTool::PlaceModels) {
            drawPlacementControls();
            return;
        }
        if (sceneEditTool_ == SceneEditTool::RoadBrush) {
            drawRoadBrushControls();
            return;
        }
        ImGui::SeparatorText("Locate Player");
        drawTerrainEditorViewControl();
        if (backend_.playerController_.active()) {
            ImGui::TextWrapped("Left click the terrain to set the player spawn.");
        } else {
            ImGui::TextWrapped("Add a player to set a spawn position.");
        }
        ImGui::TextDisabled("WASD to move, wheel to zoom\nRight drag to look");
    }
    ImGui::SeparatorText("Inspector");
    ImGui::PushItemWidth(std::max(65.0f, ImGui::GetContentRegionAvail().x * 0.53f));
    const auto draw = [&] {
        if (editorSelection_ == EditorSelection::Environment) {
            ImGui::SeparatorText("Lighting");
            session_.changed(ImGui::ColorEdit3("Ambient color", &backend_.ambientLightColor_.x, ImGuiColorEditFlags_NoInputs));
            session_.changed(ImGui::SliderFloat("Ambient intensity", &backend_.ambientLightIntensity_, 0.0f, 4.0f));
            session_.changed(ImGui::ColorEdit3("Sunlight color", &backend_.sunLightColor_.x, ImGuiColorEditFlags_NoInputs));
            session_.changed(ImGui::SliderFloat("Sunlight intensity", &backend_.sunLightIntensity_, 0.0f, 4.0f));
            auto direction = backend_.sunLightDirection_;
            if (ImGui::DragFloat3("Sunlight direction", &direction.x, 0.01f, -1.0f, 1.0f) &&
                glm::length(direction) > 0.001f) {
                backend_.sunLightDirection_ = direction;
                session_.changed();
            }
            ImGui::SeparatorText("Sky Scattering / Legacy Distance Fog");
            auto& fog = backend_.distanceFogSettings_;
            session_.changed(ImGui::Checkbox("Enabled", &fog.enabled));
            session_.changed(ImGui::DragFloat("Start", &fog.startDistance, 1.0f, 0.0f, 20000.0f));
            session_.changed(ImGui::DragFloat("Half distance", &fog.halfDistance, 1.0f, 1.0f, 20000.0f));
            session_.changed(ImGui::SliderFloat("Max opacity", &fog.maxOpacity, 0.0f, 1.0f));
            session_.changed(ImGui::ColorEdit3("Horizon", &fog.horizonColor.x, ImGuiColorEditFlags_NoInputs));
            session_.changed(ImGui::ColorEdit3("Upper sky", &fog.upperColor.x, ImGuiColorEditFlags_NoInputs));
            ImGui::SeparatorText("Environment Fog");
            auto& env = fog.environment;
            session_.changed(ImGui::Checkbox("Use environment palette", &env.enabled));
            if (env.enabled) {
                if (ImGui::ColorEdit3("Far terrain RGB", &env.color.x, ImGuiColorEditFlags_Float |
                        ImGuiColorEditFlags_DisplayRGB | ImGuiColorEditFlags_InputRGB)) {
                    env.color = glm::clamp(env.color, glm::vec3(0.0f), glm::vec3(1.0f));
                    session_.changed();
                }
                ImGui::SetItemTooltip("Linear RGB. Distant surfaces approach this color as distance fog increases.");
                if (ImGui::DragFloatRange2("Distance range", &env.startDistance, &env.endDistance,
                        5.0f, 0.0f, 20000.0f)) {
                    env.endDistance = std::max(env.endDistance, env.startDistance + 1.0f);
                    session_.changed();
                }
                session_.changed(ImGui::SliderFloat("Distance opacity", &env.opacity, 0.0f, 1.0f,
                    "%.2f", ImGuiSliderFlags_AlwaysClamp));
                if (ImGui::DragFloatRange2("Height range", &env.baseHeight, &env.topHeight,
                        1.0f, -2000.0f, 8000.0f)) {
                    env.topHeight = std::max(env.topHeight, env.baseHeight + 1.0f);
                    session_.changed();
                }
                session_.changed(ImGui::SliderFloat("Height opacity", &env.heightOpacity, 0.0f, 1.0f,
                    "%.2f", ImGuiSliderFlags_AlwaysClamp));
                session_.changed(ImGui::ColorEdit3("Height color", &env.heightColor.x,
                    ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_InputRGB));
            }
            if (backend_.terrainScene_) {
                session_.changed(ImGui::SliderFloat("Floating mist", &fog.floatingMistOpacity,
                    0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp));
            }
            if (backend_.gpu_.targets.hdrComposition_ && ImGui::CollapsingHeader("HDR")) {
                auto& hdr = backend_.hdrSettings_;
                session_.changed(ImGui::DragFloat("Exposure", &hdr.exposure, 0.01f, 0.01f, 10.0f));
                session_.changed(ImGui::DragFloat("Bloom threshold", &hdr.bloomThreshold, 0.01f, 0.0f, 10.0f));
                session_.changed(ImGui::DragFloat("Bloom smoothing", &hdr.bloomSmoothing, 0.01f, 0.0f, 1.0f));
                session_.changed(ImGui::DragFloat("Bloom intensity", &hdr.bloomIntensity, 0.01f, 0.0f, 10.0f));
                session_.changed(ImGui::DragFloat("Bloom radius", &hdr.bloomRadius, 0.01f, 0.0f, 4.0f));
                session_.changed(ImGui::ColorEdit3("Clear color", &hdr.clearColor.x, ImGuiColorEditFlags_NoInputs));
            }
            return;
        }
        if (editorSelection_ == EditorSelection::Skybox) {
            ImGui::SeparatorText("Skybox");
            session_.changed(ImGui::Checkbox("Visible", &backend_.skyboxEnabled_));
            drawEditorTexture("Sky palette (optional)", backend_.skyboxTexturePath_, {},
                [this](const auto& path) { backend_.applySkyboxTexture(path); });
            ImGui::SeparatorText("Graphics Pipeline");
            drawEditorShader(ShaderStage::Vertex, "shader_skybox.vert", "skybox");
            drawEditorShader(ShaderStage::Fragment, "shader_skybox.frag", "skybox");
            return;
        }
        const auto drawFirstMaterial = [&](const ModelNode& node, std::string_view family) {
            const auto firstPart = [&](const auto& self, const ModelNode& current) -> const MeshPart* {
                if (!current.meshPartIndices.empty() && current.meshPartIndices.front() < session_.document().mesh.parts.size()) {
                    return &session_.document().mesh.parts[current.meshPartIndices.front()];
                }
                for (const auto& child : current.children) {
                    if (const auto* part = self(self, child)) return part;
                }
                return nullptr;
            };
            if (const auto* part = firstPart(firstPart, node)) drawEditorMaterial(backend_.materialIndexForPart(*part), family);
        };
        const auto drawGrassGrowth = [&] {
            float height = backend_.grassHeightScale_ * kDefaultGrassHeight;
            if (ImGui::SliderFloat("Average height", &height,
                0.25f * kDefaultGrassHeight, 3.0f * kDefaultGrassHeight, "%.2f m",
                ImGuiSliderFlags_AlwaysClamp)) {
                backend_.grassHeightScale_ = height / kDefaultGrassHeight;
                session_.changed();
            }
            constexpr float centimetersPerMeter = 100.0f;
            float minimumWidth = backend_.grassGrowth_.minimumBladeWidth * centimetersPerMeter;
            float maximumWidth = backend_.grassGrowth_.maximumBladeWidth * centimetersPerMeter;
            if (ImGui::DragFloatRange2("Base width range", &minimumWidth, &maximumWidth, 0.05f,
                GrassGrowthSettings::kMinBladeWidth * centimetersPerMeter,
                GrassGrowthSettings::kMaxBladeWidth * centimetersPerMeter,
                "%.1f cm", nullptr, ImGuiSliderFlags_AlwaysClamp)) {
                backend_.grassGrowth_.minimumBladeWidth = minimumWidth / centimetersPerMeter;
                backend_.grassGrowth_.maximumBladeWidth = maximumWidth / centimetersPerMeter;
                session_.changed();
            }
            session_.changed(ImGui::DragFloatRange2("Tilt range", &backend_.grassGrowth_.minimumTilt,
                &backend_.grassGrowth_.maximumTilt, 0.25f, 0.0f, GrassGrowthSettings::kMaxTilt,
                "%.1f deg", nullptr, ImGuiSliderFlags_AlwaysClamp));
            session_.changed(ImGui::SliderFloat("Direction noise size", &backend_.grassGrowth_.noiseSize,
                GrassGrowthSettings::kMinNoiseSize, GrassGrowthSettings::kMaxNoiseSize,
                "%.2f m", ImGuiSliderFlags_AlwaysClamp));
        };
        const auto drawGrassGround = [&] {
            if (backend_.gpu_.uploads.terrainMaterialMaps_) {
                ImGui::TextUnformatted("MATE material maps");
            } else {
                ImGui::TextDisabled("Terrain material maps unavailable");
            }
            if (const auto* terrain = session_.node(kTerrainSceneNodeId)) {
                drawFirstMaterial(*terrain, "terrain");
            }
        };
        if (editorSelection_ == EditorSelection::GrassGround) {
            ImGui::SeparatorText("Grass Ground");
            drawGrassGround();
            return;
        }
        if (editorSelection_ == EditorSelection::PlayerSettings && backend_.playerController_.active()) {
            ImGui::SeparatorText("Player Settings");
            const float previous = backend_.playerController_.moveSpeedMultiplier();
            float multiplier = previous;
            if (ImGui::SliderFloat("Move Speed", &multiplier,
                PlayerSettings::kMinMoveSpeedMultiplier, PlayerSettings::kMaxMoveSpeedMultiplier,
                "%.2fx", ImGuiSliderFlags_AlwaysClamp)) {
                backend_.playerController_.setMoveSpeedMultiplier(multiplier);
                session_.changed(backend_.playerController_.moveSpeedMultiplier() != previous);
            }
            float cameraDistance = backend_.playerController_.cameraFollowDistance().value_or(
                PlayerSettings::kDefaultCameraFollowDistance);
            if (ImGui::SliderFloat("Camera Distance", &cameraDistance,
                PlayerSettings::kMinCameraFollowDistance, PlayerSettings::kMaxCameraFollowDistance,
                "%.2f m", ImGuiSliderFlags_AlwaysClamp)) {
                backend_.playerController_.setCameraFollowDistance(cameraDistance);
                session_.changed();
            }
            float cameraHeight = backend_.playerController_.cameraHeight();
            if (ImGui::SliderFloat("Camera Height", &cameraHeight,
                PlayerSettings::kMinCameraHeight, PlayerSettings::kMaxCameraHeight,
                "%.2f m", ImGuiSliderFlags_AlwaysClamp)) {
                backend_.playerController_.setCameraHeight(cameraHeight);
                session_.changed();
            }
            return;
        }
        if (!selection()) {
            ImGui::TextWrapped("Select an object in the scene.");
            return;
        }
        session_.editNode(*selectedNode_, [&](ModelNode& node) {
            bool modified = false;
            ImGui::TextWrapped("%s", node.name.c_str());
            modified |= ImGui::Checkbox("Visible", &node.renderEnabled);
            if (node.objectType == SceneObjectType::RealtimeEffect) {
                modified |= backend_.drawRealtimeEffectControls(node);
                return modified;
            }
            if (node.objectType == SceneObjectType::ParticleSystem) {
                ImGui::SeparatorText("Graphics Pipeline");
                drawEditorShader(ShaderStage::Vertex, "shader_particle.vert", "particle");
                drawEditorShader(ShaderStage::Fragment, "shader_particle.frag", "particle");
                drawParticleSystemControls(node.nodeId, modified, &node);
                return modified;
            }
            if (node.nodeId == kGrassSceneNodeId) {
                ImGui::SeparatorText("Grass / LOD0");
                drawGrassGrowth();
                if (!node.children.empty()) drawFirstMaterial(node.children.front(), "grass");
                ImGui::SeparatorText("Grass Ground");
                drawGrassGround();
                return modified;
            }
            if (const auto lod = grassLodForLayer(node.nodeId - kGrassLodNodeBase)) {
                if (*lod == GrassLod::NearMesh) {
                    drawGrassGrowth();
                }
                if (*lod != GrassLod::YellowFlowerCard) drawFirstMaterial(node, "grass");
                return modified;
            }
            if (node.nodeId >= kTerrainSceneNodeId && node.nodeId < kPlayerSceneNodeId) {
                ImGui::TextDisabled("%zu / %zu chunks visible", backend_.terrainDrawCandidates_ - backend_.terrainDrawCulled_,
                    backend_.terrainDrawCandidates_);
                drawFirstMaterial(node, "terrain");
                return modified;
            }
            if (node.nodeId == kTerrainRoadSceneNodeId) {
                drawFirstMaterial(node, "road");
                return modified;
            }
            if (node.nodeId >= kWaterSceneNodeId && node.nodeId < kGrassSceneNodeId) {
                drawFirstMaterial(node, "water");
                return modified;
            }
            if (node.nodeId == kTornadoPreviewNodeId) {
                drawFirstMaterial(node, "tornado");
                return modified;
            }
            const auto* resource = backend_.sceneModelResourceForNode(node);
            if (resource && !resource->playerModel && resource->rootNodeId == node.nodeId && node.hasBounds) {
                ImGui::SeparatorText("Collision");
                auto config = session_.collider(node.nodeId);
                constexpr const char* types[] = {"None", "Box", "Sphere", "Capsule", "Convex Hull",
                    "Triangle Mesh", "Compound", "Character Capsule"};
                bool gravity = config.type == ColliderType::GravityBox;
                int type = static_cast<int>(gravity ? ColliderType::Box : config.type);
                bool update = ImGui::Combo("Collider Type", &type, types, IM_ARRAYSIZE(types));
                config.type = static_cast<ColliderType>(type);
                if (config.type == ColliderType::Box) {
                    update |= ImGui::Checkbox("Use Gravity", &gravity);
                    if (gravity) config.type = ColliderType::GravityBox;
                } else if (config.type == ColliderType::Character) {
                    auto& capsule = config.capsule;
                    update |= ImGui::DragFloat("Radius", &capsule.radius, .01f, .01f, 100.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                    capsule.height = std::max(capsule.height, 2 * capsule.radius);
                    update |= ImGui::DragFloat("Height", &capsule.height, .01f, 2 * capsule.radius, 1000.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                } else if (config.type == ColliderType::Compound) {
                    ImGui::TextDisabled("One convex hull per mesh node");
                }
                if (update) session_.setCollider(*selectedNode_, config);
                ImGui::BeginDisabled(config.type == ColliderType::None);
                ImGui::Checkbox("Show Collider", &showCollider_);
                ImGui::EndDisabled();
            }
            ImGui::SeparatorText("Transform");
            modified |= ImGui::DragFloat3("Position", &node.transformTranslation.x, 0.005f);
            modified |= ImGui::DragFloat3("Rotation", &node.transformRotationDegrees.x, 1.0f);
            modified |= ImGui::SliderFloat("Scale", &node.transformScaleFactor,
                kMinimumModelScaleFactor, kMaximumModelScaleFactor);
            drawSkeletalAnimationControls(node, modified);
            if (sceneEditMode_ && resource && !resource->playerModel) {
                if (const auto* root = session_.node(resource->rootNodeId); root && root->hasBounds) {
                    drawEquipment(root->nodeId);
                    drawEnemyPatrol(*root);
                }
            }
            if (ImGui::CollapsingHeader("Rotation Animation")) {
                modified |= ImGui::Checkbox("Rotate", &node.rotationAnimationEnabled);
                modified |= ImGui::DragFloat3("Start angle", &node.rotationAnimationInitialDegrees.x, 1.0f);
                modified |= ImGui::DragFloat3("Speed", &node.rotationAnimationSpeedDegrees.x, 1.0f);
            }
            std::string_view family = "mesh";
            if (node.nodeId == kSunSceneNodeId) family = "sun";
            if (editorPart_ && *editorPart_ < session_.document().mesh.parts.size()) {
                drawEditorMaterial(backend_.materialIndexForPart(session_.document().mesh.parts[*editorPart_]), family);
            } else {
                drawFirstMaterial(node, family);
            }
            return modified;
        });
    };
    if (!backend_.sceneStatus_.empty()) {
        if (backend_.sceneStatusFailed_) ImGui::PushStyleColor(ImGuiCol_Text, kEditorFailure);
        ImGui::TextWrapped("%s", backend_.sceneStatus_.c_str());
        if (backend_.sceneStatusFailed_) ImGui::PopStyleColor();
    }
    if (!backend_.sceneResourceWarnings_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, kEditorFailure);
        const bool expanded = ImGui::TreeNode("Scene resource warnings", "Skipped resources (%zu)",
            backend_.sceneResourceWarnings_.size());
        ImGui::PopStyleColor();
        if (expanded) {
            for (const auto& warning : backend_.sceneResourceWarnings_) {
                ImGui::TextWrapped("%s", warning.c_str());
            }
            ImGui::TreePop();
        }
    }
    draw();
    ImGui::PopItemWidth();
}

} // namespace VulkCore
#endif
