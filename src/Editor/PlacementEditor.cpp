#include "vulkcore/Renderer/Renderer.hpp"
#include "../Renderer/RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <imgui.h>
#include <glm/gtc/matrix_transform.hpp>

#include "vulkcore/Terrain/Terrain.hpp"
#include "vulkcore/Utils/SbfresLoader.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

namespace VulkCore {
using namespace renderer_detail;
namespace {
float footprintRadius(const ForestModel& model, float scale) {
    // Culling bounds include the largest wind-blown leaf cards, well outside the crown.
    if (model.meadowCrown) return model.meadowCrown->y * scale;
    const auto& bounds = model.bounds;
    return std::max(0.05f, 0.5f * std::hypot(bounds.maximum.x - bounds.minimum.x,
        bounds.maximum.z - bounds.minimum.z) * scale);
}

glm::vec2 groundPoint(const glm::vec3& position) { return {position.x, position.z}; }
} // namespace

std::vector<PlacementFootprint> DesktopEditor::placementObstacles(std::optional<std::size_t> exclude) {
    std::vector<PlacementFootprint> occupied;
    for (std::size_t i = 0; i < session_.placements().size(); ++i) {
        if (exclude && i == *exclude) continue;
        const auto& batch = session_.placements()[i];
        if (!batch.modelIndex) continue;
        const float radius = footprintRadius(backend_.forestModels_[*batch.modelIndex], batch.layout.scale);
        for (const auto& instance : batch.layout.instances) occupied.push_back({groundPoint(instance.position), radius});
    }
    const auto addBounds = [&](const TerrainChunkBounds& bounds, const glm::mat4& transform) {
        const auto middle = (bounds.minimum + bounds.maximum) * 0.5f;
        const auto center = groundPoint(glm::vec3(transform * glm::vec4(middle, 1.0f)));
        float radius = 0.0f;
        for (int corner = 0; corner < 8; ++corner) {
            const glm::vec4 point(corner & 1 ? bounds.maximum.x : bounds.minimum.x,
                corner & 2 ? bounds.maximum.y : bounds.minimum.y,
                corner & 4 ? bounds.maximum.z : bounds.minimum.z, 1.0f);
            radius = std::max(radius, glm::distance(center, groundPoint(glm::vec3(transform * point))));
        }
        occupied.push_back({center, radius});
    };
    for (const auto& tree : backend_.forestInstances_) {
        const auto& model = backend_.forestModels_[tree.modelIndex];
        if (model.meadowCrown) {
            const auto scale = glm::length(glm::vec3(tree.transform[0]));
            occupied.push_back({groundPoint(glm::vec3(tree.transform[3])), footprintRadius(model, scale)});
        } else {
            addBounds(model.bounds, tree.transform);
        }
    }
    for (const auto& resource : session_.document().models) {
        if (resource.playerModel || !backend_.isSceneNodeRenderEnabled(resource.rootNodeId)) continue;
        const auto* node = session_.node(resource.rootNodeId);
        if (node && node->hasBounds) {
            addBounds({node->boundsMinimum, node->boundsMaximum}, backend_.transformForSceneNode(resource.rootNodeId));
        }
    }
    return occupied;
}

void DesktopEditor::selectPlacement(std::size_t index) {
    selectedPlacement_ = index;
    placementClick_ = PlacementClick::Select;
    placementInstanceIndex_ = 1;
    const auto& batch = session_.placements()[index].layout;
    placementCount_ = batch.count;
    placementRadius_ = batch.radius;
    placementScale_ = batch.scale;
    placementCenter_ = batch.center;
}

void DesktopEditor::applyPlacement(glm::vec2 center, bool reroll) {
    if (!selectedPlacement_ || !backend_.terrainScene_) return;
    auto& selected = session_.placements()[*selectedPlacement_];
    if (!selected.modelIndex) return;
    auto next = selected.layout;
    next.center = center;
    next.count = std::clamp(placementCount_, 1, kMaxPlacementBatchSize);
    next.radius = std::clamp(placementRadius_, 0.0f, kMaxPlacementRadius);
    next.scale = std::clamp(placementScale_, kMinPlacementScale, kMaxPlacementScale);
    if (!std::isfinite(next.radius) || !std::isfinite(next.scale) ||
        !std::isfinite(center.x) || !std::isfinite(center.y) ||
        glm::any(glm::lessThan(center, groundPoint(backend_.terrainScene_->boundsMinimum()))) ||
        glm::any(glm::greaterThan(center, groundPoint(backend_.terrainScene_->boundsMaximum())))) {
        placementStatus_ = "Choose a center inside the terrain bounds.";
        return;
    }
    if (reroll) ++next.seed;
    std::size_t remaining = kMaxPlacedModels;
    for (std::size_t i = 0; i < session_.placements().size(); ++i) {
        if (i != *selectedPlacement_) remaining -= session_.placements()[i].layout.instances.size();
    }
    if (remaining == 0) {
        placementStatus_ = "Scene placement limit reached.";
        return;
    }
    const auto requested = next.count;
    next.count = std::min(next.count, static_cast<int>(remaining));
    next.instances = scatterPlacement(next, footprintRadius(backend_.forestModels_[*selected.modelIndex], next.scale),
        placementObstacles(selectedPlacement_), [&](glm::vec2 point) { return backend_.terrainScene_->renderedHeightAtWorld(point); });
    next.count = requested;
    if (next.instances.empty()) {
        placementStatus_ = "No free ground here. Move the center, enlarge the radius, or use a smaller scale.";
        return;
    }
    if (!session_.replacePlacement(*selectedPlacement_, std::move(next))) return;
    placementStatus_ = "Placed " + std::to_string(selected.layout.instances.size()) + " / " + std::to_string(requested) + ".";
    if (selected.layout.instances.size() < static_cast<std::size_t>(requested)) {
        placementStatus_ += " Increase the radius to fit more models.";
    }
    selectPlacement(*selectedPlacement_);
    backend_.refreshPlacementInstances();
}

void DesktopEditor::processPlacementImports() {
    if (placementImports_.empty()) return;
    if (!backend_.terrainEditorActive() || sceneEditTool_ != SceneEditTool::PlaceModels ||
        session_.pending() != SceneChange::None) {
        placementImports_.clear();
        return;
    }
    const auto materialCount = session_.document().mesh.materials.size();
    for (auto it = placementImports_.begin(); it != placementImports_.end();) {
        if (!it->point) { ++it; continue; }
        try {
            PlacementBatch batch;
            batch.model = std::filesystem::canonical(it->path);
            batch.center = *it->point;
            batch.seed = static_cast<std::uint32_t>(session_.placements().size() + 1);
            const auto model = backend_.placementModel(batch.model);
            batch.radius = std::min(kMaxPlacementRadius, std::max(batch.radius, footprintRadius(backend_.forestModels_[model], 1.0f) * 2.5f));
            if (!session_.addPlacement(std::move(batch), model)) throw std::runtime_error("Scene batch limit reached");
            selectPlacement(session_.placements().size() - 1);
            applyPlacement(*it->point, false);
        } catch (const std::exception& error) {
            placementStatus_ = error.what();
        }
        it = placementImports_.erase(it);
    }
    if (session_.document().mesh.materials.size() != materialCount) backend_.rebuildSceneGeometryResources();
}

void DesktopEditor::drawPlacementControls() {
    ImGui::SeparatorText("Place SBFRES Models");
    drawTerrainEditorViewControl();
    ImGui::TextWrapped("Drop a .sbfres or .bfres model on the terrain. Middle drag or Shift + left drag pans. Right drag orbits. Scroll zooms.");
    const auto name = [](const PlacementBatch& batch) {
        const auto bytes = batch.model.filename().u8string();
        return std::string(bytes.begin(), bytes.end());
    };
    if (ImGui::BeginCombo("Batch", selectedPlacement_ ? name(session_.placements()[*selectedPlacement_].layout).c_str() : "None")) {
        for (std::size_t i = 0; i < session_.placements().size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(name(session_.placements()[i].layout).c_str(), selectedPlacement_ == i)) selectPlacement(i);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (selectedPlacement_) {
        const auto& batch = session_.placements()[*selectedPlacement_];
        const bool hasModel = batch.modelIndex.has_value();
        const int placed = static_cast<int>(batch.layout.instances.size());
        ImGui::Text("Placed %d / %d", placed, batch.layout.count);
        ImGui::PushItemWidth(std::max(65.0f, ImGui::GetContentRegionAvail().x * 0.53f));
        ImGui::BeginDisabled(!hasModel);
        ImGui::InputInt("Count", &placementCount_);
        placementCount_ = std::clamp(placementCount_, 1, kMaxPlacementBatchSize);
        ImGui::DragFloat("Radius (m)", &placementRadius_, 0.5f, 0.0f, kMaxPlacementRadius, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::DragFloat("Scale", &placementScale_, 0.02f, kMinPlacementScale, kMaxPlacementScale, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::InputFloat2("Center X/Z", &placementCenter_.x, "%.2f");
        if (ImGui::Button("Apply layout")) applyPlacement(placementCenter_, false);
        ImGui::SameLine();
        if (ImGui::Button("Randomize")) applyPlacement(placementCenter_, true);
        if (ImGui::Button("Pick center on terrain")) placementClick_ = PlacementClick::SetCenter;
        if (placed > 0) {
            ImGui::InputInt("Instance", &placementInstanceIndex_);
            placementInstanceIndex_ = std::clamp(placementInstanceIndex_, 1, placed);
            if (ImGui::Button("Move instance")) placementClick_ = PlacementClick::MoveInstance;
        }
        ImGui::EndDisabled();
        ImGui::PopItemWidth();
        if (placementClick_ != PlacementClick::Select) {
            ImGui::TextWrapped("Click the new position on the terrain.");
            if (ImGui::Button("Cancel pick")) placementClick_ = PlacementClick::Select;
        }
        if (ImGui::Button("Remove batch")) {
            session_.removePlacement(*selectedPlacement_);
            selectedPlacement_.reset();
            placementClick_ = PlacementClick::Select;
            placementStatus_.clear();
            backend_.refreshPlacementInstances();
        }
    }
    if (!placementStatus_.empty()) ImGui::TextWrapped("%s", placementStatus_.c_str());
}

void DesktopEditor::updatePlacementTool(const glm::mat4& clipFromScene, bool overScene) {
    for (auto it = placementImports_.begin(); it != placementImports_.end();) {
        if (it->point) { ++it; continue; }
        if (const auto hit = backend_.terrainHitAtScreen(clipFromScene, it->screen)) {
            it->point = groundPoint(*hit);
            ++it;
        } else {
            placementStatus_ = "Drop the model on visible terrain.";
            it = placementImports_.erase(it);
        }
    }
    if (overScene && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (const auto hit = backend_.terrainHitAtMouse(clipFromScene)) {
            const auto point = groundPoint(*hit);
            if (placementClick_ == PlacementClick::SetCenter) {
                applyPlacement(point, false);
            } else if (placementClick_ == PlacementClick::MoveInstance && selectedPlacement_) {
                auto& batch = session_.placements()[*selectedPlacement_];
                const auto index = static_cast<std::size_t>(placementInstanceIndex_ - 1);
                if (batch.modelIndex && index < batch.layout.instances.size()) {
                    const float radius = footprintRadius(backend_.forestModels_[*batch.modelIndex], batch.layout.scale);
                    auto occupied = placementObstacles(selectedPlacement_);
                    for (std::size_t i = 0; i < batch.layout.instances.size(); ++i) {
                        if (i != index) occupied.push_back({groundPoint(batch.layout.instances[i].position), radius});
                    }
                    const auto height = backend_.terrainScene_->renderedHeightAtWorld(point);
                    if (height && placementFits(point, radius, occupied)) {
                        session_.moveInstance(*selectedPlacement_, index, {point.x, *height, point.y});
                        if (batch.layout.count == 1) placementCenter_ = point;
                        backend_.refreshPlacementInstances();
                        placementClick_ = PlacementClick::Select;
                        placementStatus_ = "Moved instance.";
                    } else {
                        placementStatus_ = "This position overlaps another model or has no ground.";
                    }
                }
            } else {
                float best = std::numeric_limits<float>::max();
                std::optional<std::pair<std::size_t, int>> closest;
                for (std::size_t b = 0; b < session_.placements().size(); ++b) {
                    const auto& batch = session_.placements()[b];
                    if (!batch.modelIndex) continue;
                    const float radius = footprintRadius(backend_.forestModels_[*batch.modelIndex], batch.layout.scale);
                    for (std::size_t i = 0; i < batch.layout.instances.size(); ++i) {
                        const auto distance = glm::distance(point, groundPoint(batch.layout.instances[i].position));
                        if (distance < best && distance <= std::max(radius, 0.5f)) {
                            best = distance;
                            closest = {b, static_cast<int>(i) + 1};
                        }
                    }
                }
                if (closest) {
                    selectPlacement(closest->first);
                    placementInstanceIndex_ = closest->second;
                }
            }
        }
    }
    if (!selectedPlacement_) return;
    const auto* viewport = ImGui::GetMainViewport();
    const auto project = [&](glm::vec2 point) -> std::optional<ImVec2> {
        const auto height = backend_.terrainScene_->renderedHeightAtWorld(point);
        if (!height) return std::nullopt;
        const auto clip = clipFromScene * glm::vec4(point.x, *height + 0.06f, point.y, 1.0f);
        if (clip.w <= 0.0f || clip.z < 0.0f || clip.z > clip.w) return std::nullopt;
        return ImVec2(viewport->Pos.x + (clip.x / clip.w + 1.0f) * viewport->Size.x * 0.5f,
            viewport->Pos.y + (clip.y / clip.w + 1.0f) * viewport->Size.y * 0.5f);
    };
    auto* draw = ImGui::GetBackgroundDrawList();
    draw->PushClipRect({sceneEditorViewport_.x, sceneEditorViewport_.y},
        {sceneEditorViewport_.z, sceneEditorViewport_.w}, true);
    const auto drawRing = [&](glm::vec2 center, float radius, ImU32 color) {
        std::optional<ImVec2> previous;
        for (int i = 0; i <= 48; ++i) {
            const float angle = glm::two_pi<float>() * static_cast<float>(i) / 48.0f;
            const auto current = project(center + radius * glm::vec2(std::cos(angle), std::sin(angle)));
            if (current && previous) draw->AddLine(*previous, *current, color, 2.0f);
            previous = current;
        }
    };
    const auto& batch = session_.placements()[*selectedPlacement_];
    if (std::isfinite(placementCenter_.x) && std::isfinite(placementCenter_.y) && std::isfinite(placementRadius_) &&
        glm::all(glm::greaterThanEqual(placementCenter_, groundPoint(backend_.terrainScene_->boundsMinimum()))) &&
        glm::all(glm::lessThanEqual(placementCenter_, groundPoint(backend_.terrainScene_->boundsMaximum())))) {
        drawRing(placementCenter_, placementRadius_, IM_COL32(73, 217, 236, 220));
    }
    if (batch.modelIndex && static_cast<std::size_t>(placementInstanceIndex_) <= batch.layout.instances.size()) {
        drawRing(groundPoint(batch.layout.instances[placementInstanceIndex_ - 1].position),
            footprintRadius(backend_.forestModels_[*batch.modelIndex], batch.layout.scale), IM_COL32(255, 201, 92, 240));
    }
    draw->PopClipRect();
}
} // namespace VulkCore
