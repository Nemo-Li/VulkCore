#include "vulkcore/Renderer/Renderer.hpp"
#include "../Renderer/RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <imgui.h>
#include <glm/gtc/matrix_transform.hpp>
#include "../Platform/EditorTrash.hpp"
#include "vulkcore/Terrain/Terrain.hpp"
#include "vulkcore/Utils/SbfresLoader.hpp"

#include <cctype>
#include <utility>

namespace VulkCore {
using namespace renderer_detail;
namespace {

namespace fs = std::filesystem;
constexpr char kResourcePayload[] = "VULKCORE_RESOURCE";
constexpr char kResourceModelPayload[] = "VULKCORE_RESOURCE_MODEL";

std::string utf8(const fs::path& path) {
    const auto bytes = path.u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

} // namespace

void DesktopEditor::initializeResourceBrowser(const std::filesystem::path& root) {
    resourceBrowser_.initialize(root);
}

void DesktopEditor::queueEditorDrop(std::vector<std::filesystem::path> paths, double x, double y) {
    if (backend_.sceneLoad_) return;
    auto& browser = resourceBrowser_;
    if (backend_.toolUiVisible() && browser.queueDrop(paths, x, y)) return;
    if (backend_.terrainEditorActive() && sceneEditTool_ == SceneEditTool::PlaceModels &&
        session_.pending() == SceneChange::None && x >= sceneEditorViewport_.x &&
        x < sceneEditorViewport_.z && y >= sceneEditorViewport_.y && y < sceneEditorViewport_.w) {
        for (auto& path : paths) {
            if (isBfresPath(path) && !isBfresTextureSidecarPath(path)) {
                placementImports_.push_back({std::move(path), {static_cast<float>(x), static_cast<float>(y)}, std::nullopt});
            }
        }
        if (!placementImports_.empty()) return;
    }
    if (sceneEditMode_ && paths.size() == 1 && isModelAssetPath(paths.front()) &&
        x >= sceneEditorViewport_.x && x < sceneEditorViewport_.z &&
        y >= sceneEditorViewport_.y && y < sceneEditorViewport_.w) {
        queueModelDrop(paths.front());
        return;
    }
    if (!paths.empty()) queueSceneOpen(paths.front());
}

void DesktopEditor::queueModelDrop(const std::filesystem::path& path) {
    if (!backend_.sceneLoad_ && session_.pending() == SceneChange::None) resourceBrowser_.pendingModelImport = path;
}

void DesktopEditor::acceptSceneModelDrop() {
    if (ImGui::AcceptDragDropPayload(kResourceModelPayload) && !resourceBrowser_.dragged.empty()) {
        queueModelDrop(resourceBrowser_.dragged);
    }
}

void DesktopEditor::processSceneModelDrop() {
    const auto path = std::exchange(resourceBrowser_.pendingModelImport, {});
    if (path.empty()) return;

    try {
        if (isBfresPath(path) && inspectBfresContent(path) != BfresContent::Model) {
            throw std::runtime_error("The selected package does not contain a model.");
        }
    } catch (const std::exception& error) {
        backend_.sceneStatusFailed_ = true;
        backend_.sceneStatus_ = "Cannot add " + utf8(path.filename()) + ": " + error.what();
        return;
    }

    const glm::vec3 worldTarget = backend_.cameraTarget_ / backend_.modelScale_ + backend_.modelCenter_;
    const glm::vec2 viewDirection(backend_.cameraTarget_.x - backend_.cameraPosition_.x, backend_.cameraTarget_.z - backend_.cameraPosition_.z);
    DropContext drop;
    try {
        drop.defaults = readImportDefaults(backend_.assetsDirectory_ / "collider-defaults.yml", path);
    } catch (const std::exception& error) {
        backend_.sceneStatusFailed_ = true;
        backend_.sceneStatus_ = std::string("Cannot read collider defaults: ") + error.what();
        return;
    }
    if (!backend_.importModelResource(path)) {
        backend_.sceneStatusFailed_ = true;
        backend_.sceneStatus_ = backend_.resourceImportStatus_;
        return;
    }

    const auto ref = session_.document().reference(session_.document().models.back().rootNodeId);
    drop.target = worldTarget;
    drop.viewDirection = viewDirection;
    drop.modelCenter = backend_.modelCenter_;
    drop.modelScale = backend_.modelScale_;
    if (backend_.playerController_.active()) drop.player = backend_.playerController_.position();
    if (backend_.terrainScene_) {
        drop.terrainCenter = backend_.terrainScene_->centerPosition();
        drop.height = [this](glm::vec2 point) { return backend_.terrainScene_->renderedHeightAtWorld(point); };
    }
    if (session_.placeImportedNode(ref, path, drop)) {
        if (sceneEditMode_) activateTool(SceneEditTool::SelectTransform);
        select(session_, ref);
    }
    backend_.sceneStatusFailed_ = false;
    backend_.sceneStatus_ = "Added " + utf8(path.filename()) + " to the scene.";
}

void DesktopEditor::selectResource(const std::filesystem::path& path) {
    if (resourceBrowser_.selected == path) return;
    resourceBrowser_.selected = path;
    backend_.resourcePreview_.reload = true;
    backend_.resourcePreview_.requestedModel.clear();
}

bool DesktopEditor::resourcePreviewVisible() const {
    return backend_.resourcePreview_.draw;
}

void DesktopEditor::drawResourceBrowser() {
    auto& browser = resourceBrowser_;
    if (ImGui::Button(browser.open ? "Resource Manager  [-]" : "Resource Manager  [+]")) {
        browser.open = !browser.open;
    }
    if (!browser.open) return;
    if (std::chrono::steady_clock::now() >= browser.nextScan) browser.scan();

    const auto setDirectory = [&](const fs::path& path) {
        browser.directory = path;
        browser.selected.clear();
        browser.status.clear();
        backend_.resourcePreview_.reload = true;
        backend_.resourcePreview_.requestedModel.clear();
        browser.scan();
    };
    const auto addDropZone = [&](const fs::path& directory, ImVec2 min, ImVec2 max) {
        if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return;
        const auto* list = ImGui::GetWindowDrawList();
        const auto clipMin = list->GetClipRectMin(), clipMax = list->GetClipRectMax();
        const auto origin = ImGui::GetMainViewport()->Pos;
        browser.dropZones.push_back({directory, std::max(min.x, clipMin.x) - origin.x,
            std::max(min.y, clipMin.y) - origin.y, std::min(max.x, clipMax.x) - origin.x,
            std::min(max.y, clipMax.y) - origin.y});
    };
    const auto acceptMove = [&](const fs::path& directory) {
        if (ImGui::BeginDragDropTarget()) {
            if ((ImGui::AcceptDragDropPayload(kResourcePayload) ||
                 ImGui::AcceptDragDropPayload(kResourceModelPayload)) && !browser.dragged.empty()) {
                browser.transfers.push_back({browser.dragged, directory, true});
            }
            ImGui::EndDragDropTarget();
        }
    };

    ImGui::SameLine();
    if (ImGui::Button("New Folder")) {
        browser.folderName.fill('\0');
        ImGui::OpenPopup("New resource folder");
    }
    if (ImGui::BeginPopupModal("New resource folder", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputTextWithHint("##Folder name", "Folder name", browser.folderName.data(),
            browser.folderName.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button("Create") || enter) {
            try {
                browser.createFolder(browser.folderName.data());
                ImGui::CloseCurrentPopup();
            } catch (const std::exception& error) {
                browser.status = error.what();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        if (!browser.status.empty()) ImGui::TextWrapped("%s", browser.status.c_str());
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) {
        browser.status.clear();
        browser.scan();
        backend_.resourcePreview_.reload = true;
    }
    if (browser.directory != browser.root) {
        const auto parent = browser.directory.parent_path();
        ImGui::SameLine();
        const bool up = ImGui::Button("Up");
        addDropZone(parent, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        acceptMove(parent);
        if (up) setDirectory(parent);
    }
    ImGui::SameLine();
    const auto relative = browser.directory.lexically_relative(browser.root);
    const auto display = relative == "." ? browser.root.filename() : browser.root.filename() / relative;
    ImGui::TextDisabled("%s/", utf8(display).c_str());
    ImGui::SetItemTooltip("%s", utf8(browser.directory).c_str());

    const float browserWidth = ImGui::GetContentRegionAvail().x * 0.37f;
    if (ImGui::BeginChild("Resource files", ImVec2(browserWidth, 0), ImGuiChildFlags_Borders)) {
        const auto min = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
        addDropZone(browser.directory, min, ImVec2(min.x + size.x, min.y + size.y));
        ImGui::TextDisabled("Drop files here or onto a folder");
        if (!browser.status.empty()) ImGui::TextWrapped("%s", browser.status.c_str());
        fs::path openFolder;
        for (const auto& entry : browser.entries) {
            const auto name = utf8(entry.path.filename());
            ImGui::PushID(name.c_str());
            const bool picked = ImGui::Selectable("##Resource", browser.selected == entry.path,
                entry.directory ? ImGuiSelectableFlags_AllowDoubleClick : ImGuiSelectableFlags_None,
                ImVec2(0, ImGui::GetTextLineHeightWithSpacing()));
            const auto rowMin = ImGui::GetItemRectMin(), rowMax = ImGui::GetItemRectMax();
            const auto label = entry.directory ? "[Folder]  " + name : name;
            ImGui::GetWindowDrawList()->AddText(ImVec2(rowMin.x + 3, rowMin.y + 2),
                ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
            if (entry.directory) {
                addDropZone(entry.path, rowMin, rowMax);
                acceptMove(entry.path);
                if ((picked && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) ||
                    (ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_Enter))) openFolder = entry.path;
                ImGui::SetItemTooltip("Double-click to open");
            } else {
                if (ImGui::BeginDragDropSource()) {
                    browser.dragged = entry.path;
                    const bool model = isModelAssetPath(entry.path);
                    ImGui::SetDragDropPayload(model ? kResourceModelPayload : kResourcePayload, nullptr, 0);
                    ImGui::TextUnformatted(name.c_str());
                    if (model) ImGui::TextDisabled("Drop in the scene or Outliner to add");
                    ImGui::EndDragDropSource();
                }
                if (picked) selectResource(entry.path);
                ImGui::SetItemTooltip("%s", name.c_str());
            }
            ImGui::PopID();
        }
        if (!openFolder.empty()) setDirectory(openFolder);
    }
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("Resource preview", ImVec2(0, 0), ImGuiChildFlags_Borders)) drawResourcePreview();
    ImGui::EndChild();
    if (!browser.selected.empty() && ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
        editorDeletePressed()) {
        browser.pendingTrash = browser.selected;
    }
}

void DesktopEditor::processCommands() {
    if (backend_.mode_ == Renderer::Mode::ModelViewer) {
        loadModelViewerDrop();
        updateViewerTexture();
    }
    processPlacementImports();
    if (flushRemoval(session_, [this](NodeRef ref) { return backend_.removeSceneNodeById(ref.nodeId, true); })) {
        backend_.sceneStatusFailed_ = false;
        backend_.sceneStatus_ = "Removed object from the scene.";
    }
    if (!resourceBrowser_.root.empty()) {
        resourceBrowser_.transferFiles();
        if (resourceBrowser_.trash(trashEditorFile)) backend_.resourcePreview_.requestedModel.clear();
        if (std::exchange(resourceBrowser_.reloadPreview, false)) backend_.resourcePreview_.reload = true;
        if (backend_.toolUiVisible() && resourceBrowser_.open) backend_.loadResourcePreview();
        resourceBrowser_.dropZones.clear();
        backend_.resourcePreview_.draw = false;
    }
    processSceneModelDrop();
    if (editorShaderApplyRequested_) {
        editorShaderApplyRequested_ = false;
        applyEditorShader();
    }
}

} // namespace VulkCore
