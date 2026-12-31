#include "vulkcore/Renderer/Renderer.hpp"
#include "RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <imgui.h>
#include <backends/imgui_impl_vulkan.h>
#include <iostream>
#include <glm/gtc/matrix_transform.hpp>
#include "SceneLoadTask.hpp"

#ifdef VULKCORE_HAS_EFFECT_EDITOR
#include "../Platform/EffectEditorView.hpp"
#endif

#include "vulkcore/Terrain/Terrain.hpp"

namespace VulkCore {
using namespace renderer_detail;

void Renderer::initializeImGui() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();
    io.FontDefault = io.Fonts->AddFontDefaultVector();
    const auto cjkFont = std::filesystem::path(VULKCORE_ASSET_DIR) / "fonts" / "SourceHanSansCN-Regular.otf";
    ImFontConfig cjkConfig;
    cjkConfig.MergeMode = true;
    cjkConfig.ExtraSizeScale = 1.18f; // Match the apparent size of the Latin glyphs at 13 px.
    cjkConfig.Flags |= ImFontFlags_NoLoadError;
    // The 1.92 Vulkan backend uploads glyphs on demand, so no fixed glyph ranges are needed.
    if (!io.Fonts->AddFontFromFileTTF(pathUtf8(cjkFont).c_str(), 0.0f, &cjkConfig)) {
        std::cerr << "warning: Could not load the ImGui Chinese font: " << cjkFont << '\n';
    }

    if (!initializeWindowImGui(gpu_.frames.context_->window())) {
        ImGui::DestroyContext();
        throw std::runtime_error("failed to initialize Dear ImGui platform backend!");
    }

    const QueueFamilyIndices queueFamilies =
        gpu_.frames.context_->findQueueFamilies(gpu_.frames.context_->physicalDevice());
    const uint32_t imageCount = static_cast<uint32_t>(gpu_.frames.swapChain_->framebuffers().size());

    ImGui_ImplVulkan_InitInfo initInfo{};
    initInfo.ApiVersion = VK_API_VERSION_1_0;
    initInfo.Instance = gpu_.frames.context_->instance();
    initInfo.PhysicalDevice = gpu_.frames.context_->physicalDevice();
    initInfo.Device = gpu_.frames.context_->device();
    initInfo.QueueFamily = queueFamilies.graphicsFamily.value();
    initInfo.Queue = gpu_.frames.context_->graphicsQueue();
    // Let the backend create a private pool with the flags it needs for
    // texture descriptor updates. The engine's material pool stays isolated.
    initInfo.DescriptorPoolSize = 1000;
    initInfo.MinImageCount = std::max(2u, imageCount);
    initInfo.ImageCount = std::max(2u, imageCount);
    initInfo.PipelineInfoMain.RenderPass = gpu_.targets.renderPass_;
    initInfo.PipelineInfoMain.Subpass = 0;
    initInfo.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;

    if (!ImGui_ImplVulkan_Init(&initInfo)) {
        shutdownWindowImGui();
        ImGui::DestroyContext();
        throw std::runtime_error("failed to initialize Dear ImGui Vulkan backend!");
    }

    imguiInitialized_ = true;
}

void Renderer::shutdownImGui() {
    if (!imguiInitialized_) {
        return;
    }

#ifdef VULKCORE_DESKTOP_EDITOR
    editor_.destroyViewerTexture();
#endif
    destroyMiniMap();
    ImGui_ImplVulkan_Shutdown();
    shutdownWindowImGui();
    ImGui::DestroyContext();
    imguiInitialized_ = false;
}


void Renderer::updateTransition(float seconds) {
    if (!transitionSettings_.enabled || !fixedFrameOutput_.empty()) return;
    transitionPlayer_.update(seconds, transitionSettings_);
    if (effectCamera_ || !authoredView_.enabled || transitionSettings_.activeFov <= 0.0f) return;

    const float amount = std::min(seconds, 0.1f) * 1.5f;
    transitionCameraFov_ = std::lerp(transitionCameraFov_,
        transitionPlayer_.active ? transitionSettings_.activeFov : authoredView_.fov, amount);
    // A player camera's position is constrained by terrain collision.
    if (playerController_.active() || editor_.sceneEditMode_) return;

    transitionCameraOffset_ = std::lerp(transitionCameraOffset_,
        transitionPlayer_.active ? transitionSettings_.distanceOffset : 0.0f, amount);
    transitionCameraDistance_ = std::lerp(transitionCameraDistance_,
        transitionCameraBaseDistance_ + transitionCameraOffset_, 0.048f);
    const glm::vec3 direction = cameraPosition_ - cameraTarget_;
    if (glm::length(direction) > 0.001f) {
        cameraPosition_ = cameraTarget_ + glm::normalize(direction) *
            std::max(0.05f, transitionCameraDistance_);
    }
}

void Renderer::updateCameraOrbit(bool viewportHovered) {
    const bool editing = editor_.sceneEditMode_ && !terrainEditorActive();
#ifdef VULKCORE_DESKTOP_EDITOR
    if (editing && !editor_.originalView_ && !editor_.terrainEditorCamera_) {
        editor_.originalView_ = DesktopEditor::CameraPose{cameraPosition_, cameraTarget_};
        cameraOrbitDragging_ = false;
    } else if (!editing && editor_.originalView_) {
        cameraPosition_ = editor_.originalView_->position;
        cameraTarget_ = editor_.originalView_->target;
        cameraBasisInitialized_ = false;
        editor_.originalView_.reset();
        cameraOrbitDragging_ = false;
    }
    if (editing) {
        const auto& io = ImGui::GetIO();
        const auto area = editor_.sceneEditorViewport_;
        viewportHovered = viewportHovered && io.MousePos.x >= area.x && io.MousePos.x < area.z &&
            io.MousePos.y >= area.y && io.MousePos.y < area.w && !io.KeyMods && !io.WantTextInput &&
            !ImGui::GetDragDropPayload() && session_.pending() == SceneChange::None &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        if (cameraOrbitDragging_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && viewportHovered &&
            io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < io.MouseDragThreshold * io.MouseDragThreshold)
            editor_.clearSelection();
    }
#endif
    if (terrainEditorActive() || (!editing && !effectCamera_ && (!authoredView_.orbitEnabled || playerController_.active())) ||
        !fixedFrameOutput_.empty()) {
        cameraOrbitDragging_ = false;
        return;
    }

    if (effectCamera_ && mode_ == Mode::Scene && viewportHovered && !editor_.sceneEditMode_ &&
        !ImGui::IsAnyItemActive() && ImGui::GetIO().MouseWheel != 0.0f) {
        const auto offset = cameraPosition_ - cameraTarget_;
        const float radius = glm::length(offset);
        if (radius > 0.0f) {
            const float zoom = std::clamp(std::exp(-0.12f * ImGui::GetIO().MouseWheel), 0.5f, 2.0f);
            const float distance = std::clamp(radius * zoom, 0.1f * modelScale_, 10000.0f * modelScale_);
            cameraPosition_ = cameraTarget_ + offset * (distance / radius);
            if (!playerController_.active() && !transitionSettings_.enabled) session_.changed();
        }
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        cameraOrbitDragging_ = viewportHovered && !ImGui::IsAnyItemActive();
        return;
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        cameraOrbitDragging_ = false;
    }
    if (editing && !ImGui::IsMouseDragging(ImGuiMouseButton_Left)) return;
    const ImVec2 delta = ImGui::GetIO().MouseDelta;
    if (!cameraOrbitDragging_ || (delta.x == 0.0f && delta.y == 0.0f)) {
        return;
    }

    const glm::vec3 offset = cameraPosition_ - cameraTarget_;
    const float radius = glm::length(offset);
    if (radius < (effectCamera_ || editing ? 0.0001f * modelScale_ : 0.05f)) return;

    const glm::vec3 up = effectCamera_ ? effectCamera_->up :
        (authoredView_.enabled ? authoredView_.up :
            (playerController_.active() ? glm::vec3(0, 1, 0) : kDefaultSceneUp));
    const float height = glm::dot(offset, up);
    glm::vec3 horizontal = offset - up * height;
    if (glm::length(horizontal) < 0.0001f) {
        const glm::vec3 reference = std::abs(up.x) < 0.9f
            ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 0.0f, 1.0f);
        horizontal = glm::cross(up, reference);
    }

    constexpr float kRadiansPerPixel = 0.005f;
    const glm::vec2 pitchLimits = glm::radians(effectCamera_ || editing ? glm::vec2(-89.0f, 89.0f) : authoredView_.orbitPitchLimits);
    const float pitch = std::clamp(
        std::asin(std::clamp(height / radius, -1.0f, 1.0f)) + delta.y * kRadiansPerPixel,
        pitchLimits.x,
        pitchLimits.y
    );
    const glm::mat4 yaw = glm::rotate(glm::mat4(1.0f), -delta.x * kRadiansPerPixel, up);
    const glm::vec3 direction(yaw * glm::vec4(glm::normalize(horizontal), 0.0f));
    cameraPosition_ = cameraTarget_ + radius * (direction * std::cos(pitch) + up * std::sin(pitch));
    cameraBasisInitialized_ = false;
    if (!editing && effectCamera_ && !playerController_.active() && !transitionSettings_.enabled) session_.changed();
}

// Sample once on the scene preparation thread. Hill shading and shorelines
// remain continuous across tile boundaries at every map zoom.
DecodedTexturePixels Renderer::bakeMiniMap(const TerrainScene& terrain, const std::atomic<bool>* cancelled) {
    constexpr int size = 512;
    const auto lo = terrain.boundsMinimum(), hi = terrain.boundsMaximum();
    const glm::vec2 step((hi.x - lo.x) / size, (hi.z - lo.z) / size);
    const float range = std::max(hi.y - lo.y, 1.0f);
    DecodedTexturePixels map;
    map.width = map.height = size;
    map.rgba.resize(size * size * 4, 255);
    std::array<float, size> north{};
    for (int y = 0; y < size; ++y) {
        if (cancelled && cancelled->load(std::memory_order_relaxed)) return {};
        float west = 0;
        for (int x = 0; x < size; ++x) {
            const auto world = glm::vec2(lo.x, lo.z) + (glm::vec2(x, y) + 0.5f) * step;
            const auto height = terrain.renderedHeightAtWorld(world);
            const float h = height.value_or(lo.y);
            glm::vec3 color(19, 35, 39);
            if (height) {
                const auto water = terrain.waterHeightAtWorld(world);
                if (water && *water >= h) {
                    color = glm::mix(glm::vec3(58, 144, 163), glm::vec3(26, 77, 109),
                        glm::smoothstep(0.0f, 16.0f, *water - h));
                } else {
                    const float elevation = (h - lo.y) / range;
                    const float slope = (x ? (h - west) / step.x : 0) + (y ? (h - north[x]) / step.y : 0);
                    color = glm::mix(glm::vec3(35, 65, 59), glm::vec3(101, 131, 80),
                        glm::smoothstep(0.0f, 0.32f, elevation));
                    color = glm::mix(color, glm::vec3(170, 163, 131), glm::smoothstep(0.32f, 0.92f, elevation));
                    color *= 1.0f + 0.25f * std::clamp(slope, -1.0f, 1.0f);
                }
            }
            north[x] = west = h;
            const auto index = 4 * (y * size + x);
            for (int c = 0; c < 3; ++c) map.rgba[index + c] = static_cast<std::uint8_t>(color[c]);
        }
    }
    return map;
}

void Renderer::destroyMiniMap() {
    if (miniMapDescriptor_) ImGui_ImplVulkan_RemoveTexture(miniMapDescriptor_);
    miniMapDescriptor_ = VK_NULL_HANDLE;
    miniMapTexture_.reset();
}

bool Renderer::drawMiniMap(const glm::vec2& viewportOrigin, const glm::vec2& viewportSize) {
    if (!miniMapVisible_ || !terrainScene_ || !physicsWorld_ || !playerController_.active() ||
        !fixedFrameOutput_.empty()) {
        return false;
    }

    const auto& worldMinimum = terrainScene_->boundsMinimum();
    const auto& worldMaximum = terrainScene_->boundsMaximum();
    const float worldWidth = worldMaximum.x - worldMinimum.x;
    const float worldDepth = worldMaximum.z - worldMinimum.z;
    if (!std::isfinite(worldWidth) || !std::isfinite(worldDepth) ||
        worldWidth <= std::numeric_limits<float>::epsilon() ||
        worldDepth <= std::numeric_limits<float>::epsilon()) {
        return false;
    }

    constexpr float margin = 14.0f;
    constexpr ImVec2 padding(10.0f, 8.0f);
    const float lineHeight = ImGui::GetTextLineHeightWithSpacing();
    const float maxWidth = viewportSize.x - 2.0f * (margin + padding.x);
    const float maxHeight = viewportSize.y - 2.0f * (margin + padding.y) - lineHeight;
    const bool showCoordinates = std::min(maxWidth, maxHeight - lineHeight) >= 128.0f;
    const bool hasRoads = terrainScene_->hasRoadLayout();
    const float canvasSide = std::min({hasRoads ? 222.0f : 196.0f,
        maxWidth, maxHeight - (showCoordinates ? lineHeight : 0.0f)});
    if (canvasSide < 64.0f) return false;

    const ImVec2 windowSize(canvasSide + 2.0f * padding.x,
        canvasSide + 2.0f * padding.y + lineHeight * (showCoordinates ? 2.0f : 1.0f));
    ImGui::SetNextWindowPos(ImVec2(viewportOrigin.x + viewportSize.x - margin - windowSize.x,
        viewportOrigin.y + viewportSize.y - margin - windowSize.y));
    ImGui::SetNextWindowSize(windowSize);
    ImGui::SetNextWindowBgAlpha(0.88f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    if (!ImGui::Begin("Mini Map", nullptr, flags)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        return false;
    }
    const bool hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);

    ImGui::TextUnformatted("Mini Map");
#ifdef VULKCORE_DESKTOP_EDITOR
    if (canvasSide >= 90.0f) {
        ImGui::SameLine();
        ImGui::TextDisabled("[M]");
    }
#endif
    const ImVec2 canvasMinimum = ImGui::GetCursorScreenPos();
    const bool clickToMove = playerController_.clickToMoveEnabled() && !editor_.sceneEditMode_;
    ImGui::InvisibleButton("##MiniMapCanvas", ImVec2(canvasSide, canvasSide),
        clickToMove ? ImGuiButtonFlags_MouseButtonRight : ImGuiButtonFlags_MouseButtonLeft);
    const bool mapHovered = ImGui::IsItemHovered();
    const bool mapClicked = ImGui::IsItemClicked(clickToMove ? ImGuiMouseButton_Right : ImGuiMouseButton_Left);

    const auto& position = playerController_.position();
    const glm::vec2 worldMin(worldMinimum.x, worldMinimum.z);
    const glm::vec2 extent(worldWidth, worldDepth);
    if (mapHovered && hasRoads) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        miniMapZoom_ = std::clamp(miniMapZoom_ * std::exp(0.20f * ImGui::GetIO().MouseWheel), 1.0f, 12.0f);
    }
    // The background, paths, markers and inverse click projection share this view.
    const float zoom = hasRoads ? miniMapZoom_ : 1.0f;
    const float scale = canvasSide * zoom / std::max(worldWidth, worldDepth);
    const glm::vec2 viewSize = extent / zoom;
    const glm::vec2 viewMin = worldMin + glm::clamp(glm::vec2(position.x, position.z) - worldMin - viewSize * 0.5f,
        glm::vec2(0), extent - viewSize);
    const ImVec2 mapSize(viewSize.x * scale, viewSize.y * scale);
    const ImVec2 mapMinimum(canvasMinimum.x + (canvasSide - mapSize.x) * 0.5f,
        canvasMinimum.y + (canvasSide - mapSize.y) * 0.5f);
    const ImVec2 mapMaximum(mapMinimum.x + mapSize.x, mapMinimum.y + mapSize.y);
    const auto worldToMap = [&](float x, float z) {
        return ImVec2(mapMinimum.x + (x - viewMin.x) * scale,
            mapMinimum.y + (z - viewMin.y) * scale);
    };

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(canvasMinimum,
        ImVec2(canvasMinimum.x + canvasSide, canvasMinimum.y + canvasSide), IM_COL32(10, 18, 18, 255), 5.0f);
    drawList->PushClipRect(mapMinimum, mapMaximum, true);
    if (miniMapTexture_) {
        if (!miniMapDescriptor_) {
            miniMapDescriptor_ = ImGui_ImplVulkan_AddTexture(miniMapTexture_->imageView(),
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        const auto uv = (viewMin - worldMin) / extent;
        drawList->AddImage((ImTextureID)miniMapDescriptor_, mapMinimum, mapMaximum,
            {uv.x, uv.y}, {uv.x + 1.0f / zoom, uv.y + 1.0f / zoom});
    } else if (terrainScene_->isMeadow()) {
        drawList->AddCircleFilled(worldToMap(0, 0), mapSize.x * 0.5f, IM_COL32(84, 133, 48, 255));
    }

    // Draw the dark borders first to leave junctions open. At overview
    // scale hundreds of curve samples can project onto a single pixel.
    std::vector<ImVec2> points;
    for (bool outline : {true, false}) {
        for (const auto& path : terrainScene_->roadPaths()) {
            if (path.points.size() < 2) continue;
            const bool mainRoad = path.width >= 3.2f;
            const float width = (mainRoad ? 2.35f : 1.45f) * std::clamp(std::sqrt(zoom / 3.0f), 0.70f, 1.5f);
            const ImU32 ink = outline ? IM_COL32(12, 10, 6, 232) :
                mainRoad ? IM_COL32(255, 158, 42, 255) : IM_COL32(245, 218, 151, 255);
            const auto flush = [&] {
                if (points.size() > 1) {
                    drawList->AddPolyline(points.data(), static_cast<int>(points.size()), ink,
                        width + (outline ? 1.45f : 0.0f));
                }
                points.clear();
            };
            auto prev = worldToMap(path.points.front().x, path.points.front().y);
            for (std::size_t i = 1; i < path.points.size(); ++i) {
                const auto v = worldToMap(path.points[i].x, path.points[i].y);
                if (std::max(v.x, prev.x) < mapMinimum.x - 4 || std::min(v.x, prev.x) > mapMaximum.x + 4 ||
                    std::max(v.y, prev.y) < mapMinimum.y - 4 || std::min(v.y, prev.y) > mapMaximum.y + 4) {
                    if (!points.empty()) flush();
                } else {
                    if (points.empty()) points.push_back(prev);
                    const float dx = v.x - points.back().x, dy = v.y - points.back().y;
                    if (i + 1 == path.points.size() || dx * dx + dy * dy >= 1.0f) points.push_back(v);
                }
                prev = v;
            }
            flush();
        }
    }

    const auto marker = worldToMap(position.x, position.z);
    const float yaw = playerController_.facingYawRadians();
    const ImVec2 facing(std::sin(yaw), std::cos(yaw));
    const ImVec2 right(-facing.y, facing.x);
    if (playerMoveMarker_) {
        const auto& target = playerMoveMarker_->position;
        const auto point = worldToMap(target.x, target.z);
        const auto diamond = [&](float size, ImU32 color) {
            drawList->AddQuadFilled({point.x, point.y - size}, {point.x + size, point.y},
                {point.x, point.y + size}, {point.x - size, point.y}, color);
        };
        diamond(5.5f, IM_COL32(28, 51, 32, 245));
        diamond(3.5f, IM_COL32(255, 218, 106, 255));
    }
    drawList->AddCircleFilled(marker, 9.0f, IM_COL32(3, 12, 17, 251));
    drawList->AddCircle(marker, 9.0f, IM_COL32(255, 245, 192, 255), 24, 1.25f);
    drawList->AddTriangleFilled(
        ImVec2(marker.x + facing.x * 7.5f, marker.y + facing.y * 7.5f),
        ImVec2(marker.x - facing.x * 4.0f + right.x * 5.0f, marker.y - facing.y * 4.0f + right.y * 5.0f),
        ImVec2(marker.x - facing.x * 4.0f - right.x * 5.0f, marker.y - facing.y * 4.0f - right.y * 5.0f),
        IM_COL32(255, 238, 102, 255));
    drawList->AddCircleFilled({mapMinimum.x + 14, mapMinimum.y + 15}, 10, IM_COL32(4, 12, 11, 210));
    drawList->AddText({mapMinimum.x + 10, mapMinimum.y + 8}, IM_COL32(255, 248, 221, 255), "N");
    drawList->PopClipRect();
    if (hasRoads && canvasSide >= 196.0f) {
        // Fit a whole number of metres in the right side of the map header.
        const float metres = scale < 0.065f ? 1000 : scale < 0.13f ? 500 : scale < 0.30f ? 200 : 100;
        const float x = mapMaximum.x, y = canvasMinimum.y - lineHeight * 0.65f;
        const float left = x - scale * metres;
        const ImU32 ink = IM_COL32(237, 224, 164, 255);
        drawList->AddLine({left, y}, {x, y}, ink);
        for (float end : {left, x}) drawList->AddLine({end, y - 3}, {end, y + 3}, ink);
        const char* label = metres == 1000 ? "1 km" : metres == 500 ? "500 m" : metres == 200 ? "200 m" : "100 m";
        const ImVec2 size = ImGui::CalcTextSize(label);
        drawList->AddText({left - size.x - 6, y - size.y * 0.5f}, ink, label);
    }
    drawList->AddRect(mapMinimum, mapMaximum, IM_COL32(223, 238, 205, 185), 3.0f, 0, 1.4f);

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (mapHovered && mouse.x >= mapMinimum.x && mouse.x < mapMaximum.x &&
        mouse.y >= mapMinimum.y && mouse.y < mapMaximum.y) {
        const glm::vec2 destination(viewMin.x + (mouse.x - mapMinimum.x) / scale,
            viewMin.y + (mouse.y - mapMinimum.y) / scale);
        if (const auto height = terrainScene_->renderedHeightAtWorld(destination)) {
            if (clickToMove) {
                if (canIssuePlayerMove()) {
                    ImGui::SetTooltip("Right-click to move to X %.1f, Z %.1f", destination.x, destination.y);
                    if (mapClicked) issuePlayerMove({destination.x, *height, destination.y});
                }
            } else {
                ImGui::SetTooltip("Travel to X %.1f, Z %.1f", destination.x, destination.y);
                if (mapClicked && playerController_.teleport(*terrainScene_, *physicsWorld_, destination)) {
                    updatePlayerCamera();
                }
            }
        } else {
            ImGui::SetTooltip("No traversable terrain here");
        }
    }

    if (showCoordinates) {
        if (playerController_.debugModeEnabled() && canvasSide >= 174.0f) {
            ImGui::Text("X %.0f  Y %.0f  Z %.0f", position.x, position.y, position.z);
        } else {
            ImGui::Text("X %.0f  Z %.0f", position.x, position.z);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    return hovered;
}

void Renderer::buildSceneLoadingFrame() {
    ImGui_ImplVulkan_NewFrame();
    newWindowImGuiFrame(gpu_.frames.context_->window(), gpu_.frames.swapChain_->extent());
    ImGui::NewFrame();
#ifdef VULKCORE_HAS_EFFECT_EDITOR
    if (effectEditorView_) effectEditorView_->hide();
#endif
    const int progress = sceneLoad_->progress();
    const auto* viewport = ImGui::GetMainViewport();
    const float width = std::clamp(viewport->WorkSize.x * 0.72f, 1.0f, 460.0f);
    ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(width, 0.0f));
    constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##SceneLoading", nullptr, flags)) {
        const auto name = pathUtf8(loadingScenePath_.filename());
        ImGui::TextWrapped("Loading %s", name.c_str());
        ImGui::ProgressBar(static_cast<float>(progress) / 100.0f, ImVec2(-1.0f, 0.0f));
        const char* stage = "Reading scene";
        if (progress >= 83) stage = "Preparing material textures";
        else if (progress >= 75) stage = "Preparing scene settings and shaders";
        else if (progress >= 69) stage = "Uploading terrain textures";
        else if (progress >= 68) stage = "Building terrain collision";
        else if (progress >= 65) stage = "Assembling scene";
        else if (progress >= 52) stage = "Decoding terrain textures";
        else if (progress >= 36) stage = "Loading models";
        else if (progress >= 20) stage = "Building terrain geometry";
        else if (progress >= 4) stage = "Reading terrain and water";
        ImGui::TextUnformatted(stage);
    }
    ImGui::End();
}

bool Renderer::buildImGuiFrame() {
    ImGui_ImplVulkan_NewFrame();
    newWindowImGuiFrame(gpu_.frames.context_->window(), gpu_.frames.swapChain_->extent());
    ImGui::NewFrame();

#ifdef VULKCORE_DESKTOP_EDITOR
    if (mode_ == Mode::ModelViewer) return editor_.drawModelViewerUi();
#endif

#ifdef VULKCORE_DESKTOP_EDITOR
    if (!fullscreen_ && ImGui::IsKeyPressed(ImGuiKey_F3, false)) {
        toolUiVisible_ = !toolUiVisible_;
        if (!toolUiVisible_) editor_.sceneEditMode_ = false;
    }
#endif
#ifdef VULKCORE_HAS_EFFECT_EDITOR
    if (!toolUiVisible() && effectEditorView_) effectEditorView_->hide();
#endif
    const auto& io = ImGui::GetIO();
    const bool sceneShortcuts = io.KeyMods == 0 && !io.WantTextInput &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
#ifdef VULKCORE_DESKTOP_EDITOR
    if (sceneShortcuts && !ImGui::IsAnyItemActive() && !ImGui::GetDragDropPayload() &&
        ImGui::IsKeyPressed(ImGuiKey_X, false)) {
        editor_.queueSceneClose();
    }
    if (!fullscreen_ && sceneShortcuts && fixedFrameOutput_.empty() && ImGui::IsKeyPressed(ImGuiKey_F5, false)) {
        editor_.setSceneEditMode(!editor_.sceneEditMode_);
    }
#endif
    if (playerController_.active() && ImGui::IsKeyPressed(ImGuiKey_F2, false)) {
        playerController_.setDebugModeEnabled(!playerController_.debugModeEnabled());
    }
    if (terrainScene_ && playerController_.active() && sceneShortcuts && !ImGui::IsAnyItemActive()) {
        if (ImGui::IsKeyPressed(ImGuiKey_M, false)) {
            miniMapVisible_ = !miniMapVisible_;
        }
        if (!editor_.sceneEditMode_ && !effectCamera_ && ImGui::IsKeyPressed(ImGuiKey_T, false)) {
            playerController_.recenterFollowCamera();
        }
    }
    if (transitionSettings_.enabled) {
        const bool held = !editor_.sceneEditMode_ && !playerController_.debugModeEnabled() &&
            ImGui::IsKeyDown(ImGuiKey_Space) &&
            (cameraOrbitDragging_ || !ImGui::IsAnyItemActive());
        if (held != transitionHeld_) {
            transitionHeld_ = held;
            transitionPlayer_.loop = false;
            transitionPlayer_.play(held, transitionSettings_);
        }
    }
    bool viewportHovered = !io.WantCaptureMouse;
#ifdef VULKCORE_DESKTOP_EDITOR
    if (toolUiVisible()) {
        viewportHovered = editor_.drawGameEditor();
    } else
#endif
    {
        const auto* viewport = ImGui::GetMainViewport();
        glm::vec2 viewportSize(viewport->WorkSize.x, viewport->WorkSize.y);
#ifdef VULKCORE_OHOS
        // Leave room for the touch controls along the bottom of the screen.
        viewportSize.y *= 0.75f;
#endif
        if (drawMiniMap({viewport->WorkPos.x, viewport->WorkPos.y}, viewportSize)) viewportHovered = false;
    }
    updateCameraOrbit(viewportHovered);
    return viewportHovered;
}


} // namespace VulkCore
