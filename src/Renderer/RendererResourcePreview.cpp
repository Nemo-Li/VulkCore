#include "vulkcore/Renderer/Renderer.hpp"
#include "RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <imgui.h>
#include <backends/imgui_impl_vulkan.h>
#include <glm/gtc/matrix_transform.hpp>

#include "vulkcore/Utils/SbfresLoader.hpp"

namespace VulkCore {
using namespace renderer_detail;
namespace {

namespace fs = std::filesystem;
constexpr VkExtent2D kPreviewExtent{768, 480};
constexpr float kAspect = static_cast<float>(kPreviewExtent.width) / kPreviewExtent.height;
constexpr float kFov = 45.0f;

std::string filename(const fs::path& path) {
    const auto name = path.filename().u8string();
    return {reinterpret_cast<const char*>(name.data()), name.size()};
}

std::string lowerStem(const fs::path& path) {
    auto name = filename(path.stem());
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return std::tolower(c); });
    return name;
}

std::string animationModelStem(const fs::path& path) {
    const auto name = lowerStem(path);
    for (const std::string_view suffix : {"_animation", ".animation", "-animation", "_anim", ".anim", "-anim"}) {
        if (name.ends_with(suffix)) return name.substr(0, name.size() - suffix.size());
    }
    return {};
}

glm::vec3 fittedCamera() {
    const float distance = 1.12f / std::sin(glm::radians(kFov * 0.5f));
    return distance * glm::normalize(glm::vec3(0.62f, 0.28f, 1.0f));
}

void orbitPreview(glm::vec3& camera, ImVec2 delta) {
    constexpr float sensitivity = 0.005f;
    const float radius = glm::length(camera);
    const float yaw = std::atan2(camera.x, camera.z) - delta.x * sensitivity;
    const float pitch = std::clamp(std::asin(std::clamp(camera.y / radius, -1.0f, 1.0f)) +
        delta.y * sensitivity, glm::radians(-85.0f), glm::radians(85.0f));
    camera = radius * glm::vec3(std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch));
}

} // namespace

void Renderer::loadResourcePreview() {
    auto& preview = resourcePreview_;
    if (preview.reload) {
        if (preview.indices) gpu_.frames.context_->waitIdle();
        destroyResourcePreviewBuffers();
        preview.mesh = {};
        preview.model.clear();
        preview.animation.clear();
        preview.modelChoices.clear();
        preview.message.clear();
        preview.targetsFailed = false;
        preview.reload = false;
        const auto& selected = editor_.resourceBrowser_.selected;
        if (selected.empty()) return;
        if (!isBfresPath(selected)) {
            preview.message = "Preview is available for SBFRES and BFRES models and skeletal animations.";
            return;
        }
        if (isBfresTextureSidecarPath(selected)) {
            preview.message = "Texture companion. Select its model to preview it.";
            return;
        }
        try {
            const auto content = inspectBfresContent(selected);
            if (content == BfresContent::Texture) {
                preview.message = "Open this texture package in SBFRES Viewer to browse its textures.";
                return;
            }
            if (content == BfresContent::Other) {
                preview.message = "This package has no model or skeletal animation to preview.";
                return;
            }
            if (content == BfresContent::Model) {
                preview.model = selected;
                for (const auto& entry : editor_.resourceBrowser_.entries) {
                    if (!entry.directory && isBfresPath(entry.path) &&
                        animationModelStem(entry.path) == lowerStem(selected)) {
                        preview.animation = entry.path;
                        break;
                    }
                }
                if (!preview.animation.empty()) {
                    try {
                        preview.mesh = loadSbfresMesh(preview.model, {}, preview.animation);
                    } catch (const std::exception& error) {
                        // A broken companion should not prevent viewing the model.
                        preview.message = error.what();
                        preview.animation.clear();
                    }
                }
                if (preview.mesh.indices.empty()) preview.mesh = loadSbfresMesh(preview.model, {}, {}, true);
            } else {
                preview.animation = selected;
                const auto expected = animationModelStem(selected);
                for (const auto& entry : editor_.resourceBrowser_.entries) {
                    if (entry.directory || !isBfresPath(entry.path) || entry.path == selected ||
                        isBfresTextureSidecarPath(entry.path) || !animationModelStem(entry.path).empty()) continue;
                    preview.modelChoices.push_back(entry.path);
                    if (lowerStem(entry.path) == expected) preview.model = entry.path;
                }
                if (std::find(preview.modelChoices.begin(), preview.modelChoices.end(), preview.requestedModel)
                    != preview.modelChoices.end()) {
                    preview.model = preview.requestedModel;
                }
                if (preview.model.empty() && preview.modelChoices.size() == 1) preview.model = preview.modelChoices.front();
                if (preview.model.empty()) {
                    preview.message = preview.modelChoices.empty()
                        ? "Put a compatible model in the same folder to preview this animation."
                        : "Choose a model to preview this animation.";
                    return;
                }
                preview.mesh = loadSbfresMesh(preview.model, {}, preview.animation);
            }
            preview.modelIndex = defaultPreviewModel(preview.mesh, true);
            preview.camera = fittedCamera();
            createResourcePreviewBuffers();
        } catch (const std::exception& error) {
            destroyResourcePreviewBuffers();
            preview.mesh = {};
            preview.message = error.what();
        }
    }
    if (preview.indices && !preview.targetsFailed && !preview.images.front()) {
        try {
            createResourcePreviewTargets();
        } catch (const std::exception& error) {
            destroyResourcePreviewTargets();
            preview.targetsFailed = true;
            preview.message = error.what();
        }
    }
}

void DesktopEditor::drawResourcePreview() {
    auto& preview = backend_.resourcePreview_;
    const auto& selected = resourceBrowser_.selected;
    if (selected.empty()) {
        ImGui::TextDisabled("Select an SBFRES or BFRES file to preview");
        return;
    }
    if (preview.reload) {
        ImGui::TextDisabled("Loading preview...");
        return;
    }
    const bool hasImage = preview.indices && preview.images[backend_.gpu_.frames.currentFrame_];
    if (hasImage) {
        const float width = ImGui::GetContentRegionAvail().x;
        const float height = ImGui::GetContentRegionAvail().y;
        const float areaWidth = width * (width < 440.0f ? 0.52f : 0.60f);
        const float imageWidth = std::min(areaWidth, height * kAspect);
        if (imageWidth < 1.0f) return;
        const ImVec2 size(imageWidth, imageWidth / kAspect);
        const auto position = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("Orbit model", size);
        ImGui::GetWindowDrawList()->AddImage((ImTextureID)preview.images[backend_.gpu_.frames.currentFrame_], position,
            ImVec2(position.x + size.x, position.y + size.y));
        preview.draw = ImGui::IsItemVisible();
        const auto& io = ImGui::GetIO();
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            orbitPreview(preview.camera, io.MouseDelta);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
            const auto newDistance = std::clamp(glm::length(preview.camera) * std::exp(-0.16f * io.MouseWheel),
                0.2f, 60.0f);
            preview.camera = newDistance * glm::normalize(preview.camera);
        }
        ImGui::SameLine();
    }

    if (ImGui::BeginChild("Preview controls", ImVec2(0, 0))) {
        ImGui::TextWrapped("%s", filename(selected).c_str());
        if (!preview.modelChoices.empty()) {
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##Animation model", preview.model.empty()
                    ? "Choose model..." : filename(preview.model).c_str())) {
                for (const auto& model : preview.modelChoices) {
                    if (ImGui::Selectable(filename(model).c_str(), model == preview.model)) {
                        preview.requestedModel = model;
                        preview.reload = true;
                    }
                }
                ImGui::EndCombo();
            }
        }
        if (hasImage) {
            if (drawPreviewModelPicker(preview.mesh, preview.modelIndex)) preview.camera = fittedCamera();
            if (ImGui::Button("Fit view")) preview.camera = fittedCamera();
            ImGui::SetItemTooltip("Left-drag the preview to orbit, scroll to zoom");
            const auto nodeId = preview.mesh.hierarchy.children[preview.modelIndex].nodeId;
            for (auto& instance : preview.mesh.skeletalAnimationInstances) {
                if (instance.rootNodeId == nodeId && instance.animationCount > 0) {
                    ImGui::SeparatorText("Skeletal Animation");
                    ImGui::PushItemWidth(std::max(40.0f, ImGui::GetContentRegionAvail().x * 0.55f));
                    drawAnimationPlayback(preview.mesh, instance);
                    ImGui::PopItemWidth();
                    break;
                }
            }
        }
        if (!preview.message.empty()) ImGui::TextWrapped("%s", preview.message.c_str());
    }
    ImGui::EndChild();
}

void Renderer::createResourcePreviewBuffers() {
    gpu_.uploadPreview(resourcePreview_, resourcePreview_.mesh);
}

void Renderer::destroyResourcePreviewBuffers() {
    gpu_.releasePreview(resourcePreview_);
}

void Renderer::createResourcePreviewTargets() {
    auto& preview = resourcePreview_;
    for (std::size_t i = 0; i < kMaxFramesInFlight; ++i) {
        auto& target = preview.targets[i];
        gpu_.createSceneRenderTarget(target, kPreviewExtent, false);
        preview.images[i] = ImGui_ImplVulkan_AddTexture(target.colorImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        if (!preview.images[i]) throw std::runtime_error("Could not register the preview image.");
    }
}

void Renderer::destroyResourcePreviewTargets() {
    auto& preview = resourcePreview_;
    for (std::size_t i = 0; i < kMaxFramesInFlight; ++i) {
        if (preview.images[i]) ImGui_ImplVulkan_RemoveTexture(preview.images[i]);
        preview.images[i] = VK_NULL_HANDLE;
        gpu_.destroySceneRenderTarget(preview.targets[i]);
    }
}

PreviewView Renderer::previewView() const {
    return {resourcePreview_.mesh, resourcePreview_.modelIndex, resourcePreview_.camera, kFov, kAspect};
}

} // namespace VulkCore
