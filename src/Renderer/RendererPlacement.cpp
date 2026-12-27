#include "RendererImplementation.hpp"

#include "vulkcore/Terrain/Terrain.hpp"
#include "vulkcore/Utils/SbfresLoader.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

namespace VulkCore {
namespace {

// Cluster nearby vertices and remove collapsed triangles. Keep original vertex
// attributes and draw ranges for each material. Native index LODs take priority.
void completePlacementLods(MeshData& mesh) {
    for (auto& part : mesh.parts) {
        for (std::size_t level = 0; level < part.lowerLods.size(); ++level) {
            if (part.lowerLods[level].indexCount) continue;
            const auto source = part.indexRange(level);
            if (source.indexCount <= 12) continue;
            glm::vec3 minimum(std::numeric_limits<float>::max());
            glm::vec3 maximum(std::numeric_limits<float>::lowest());
            for (std::uint32_t i = 0; i < source.indexCount; ++i) {
                const auto point = mesh.vertices[mesh.indices[source.firstIndex + i]].position;
                minimum = glm::min(minimum, point);
                maximum = glm::max(maximum, point);
            }
            const auto extent = maximum - minimum;
            const float width = std::max({extent.x, extent.y, extent.z});
            if (!std::isfinite(width) || width <= 0.0f) continue;
            std::vector<std::uint32_t> best;
            const int firstGrid = level == 0 ? 16 : 8;
            for (int grid = firstGrid; grid >= 2; grid /= 2) {
                std::map<std::array<int, 3>, std::uint32_t> representatives;
                std::vector<std::uint32_t> reduced;
                reduced.reserve(source.indexCount);
                const auto remap = [&](std::uint32_t original) {
                    const glm::vec3 cell = (mesh.vertices[original].position - minimum) / width * static_cast<float>(grid);
                    const std::array key{static_cast<int>(cell.x), static_cast<int>(cell.y), static_cast<int>(cell.z)};
                    return representatives.try_emplace(key, original).first->second;
                };
                for (std::uint32_t i = 0; i + 2 < source.indexCount; i += 3) {
                    const auto a = remap(mesh.indices[source.firstIndex + i]);
                    const auto b = remap(mesh.indices[source.firstIndex + i + 1]);
                    const auto c = remap(mesh.indices[source.firstIndex + i + 2]);
                    if (a != b && a != c && b != c) reduced.insert(reduced.end(), {a, b, c});
                }
                if (!reduced.empty() && reduced.size() < source.indexCount) {
                    best = std::move(reduced);
                    if (best.size() * 4 <= source.indexCount * 3ull) break;
                }
            }
            if (!best.empty()) {
                part.lowerLods[level] = {static_cast<std::uint32_t>(mesh.indices.size()),
                    static_cast<std::uint32_t>(best.size())};
                mesh.indices.insert(mesh.indices.end(), best.begin(), best.end());
            }
        }
    }
}

#ifndef VULKCORE_OHOS
float footprintRadius(const TerrainChunkBounds& bounds, float scale) {
    return std::max(0.05f, 0.5f * std::hypot(bounds.maximum.x - bounds.minimum.x,
        bounds.maximum.z - bounds.minimum.z) * scale);
}

glm::vec2 groundPoint(const glm::vec3& position) { return {position.x, position.z}; }
#endif

} // namespace

std::size_t Renderer::placementModel(const std::filesystem::path& path) {
    const auto resolved = std::filesystem::canonical(path);
    if (const auto existing = placementModels_.find(resolved); existing != placementModels_.end()) {
        return existing->second;
    }
    if (!isBfresPath(resolved) || isBfresTextureSidecarPath(resolved)) {
        throw std::runtime_error("Choose a supported .sbfres or .bfres model archive");
    }
    auto mesh = loadSbfresMesh(resolved, {}, {}, false, nullptr, {}, true);
    if (!mesh.hierarchy.hasBounds || mesh.parts.empty()) throw std::runtime_error("Model has no renderable bounds");
    completePlacementLods(mesh);
    const auto index = appendStaticModel(std::move(mesh));
    placementModels_.emplace(resolved, index);
    return index;
}

void Renderer::refreshPlacementInstances() {
    placementInstances_.clear();
    std::vector<TerrainDetailTree> detailTrees;
    const auto addDetailTree = [&](glm::vec3 root, const TerrainChunkBounds& bounds, float scale) {
        const glm::vec3 extent = bounds.maximum - bounds.minimum;
        const float radius = 0.5f * std::max(extent.x, extent.z) * scale;
        detailTrees.push_back({root, std::clamp(radius, 0.6f, 8.0f)});
    };
    if (terrainDetailsEnabled_) {
        for (const auto& tree : forestInstances_) {
            addDetailTree(glm::vec3(tree.transform[3]), forestModels_[tree.modelIndex].bounds,
                glm::length(glm::vec3(tree.transform[0])));
        }
    }
    for (const auto& batch : placementBatches_) {
        if (!batch.modelIndex) continue;
        const auto& bounds = forestModels_[*batch.modelIndex].bounds;
        const glm::vec3 pivot((bounds.minimum.x + bounds.maximum.x) * 0.5f, bounds.minimum.y,
            (bounds.minimum.z + bounds.maximum.z) * 0.5f);
        const auto modelName = batch.layout.model.stem().string();
        const bool isTree = terrainDetailsEnabled_ && modelName.starts_with("Obj_Tree");
        for (const auto& instance : batch.layout.instances) {
            if (isTree) addDetailTree(instance.position, bounds, batch.layout.scale);
            auto transform = glm::translate(glm::mat4(1.0f), instance.position);
            transform = glm::rotate(transform, instance.yaw, glm::vec3(0, 1, 0));
            transform = glm::scale(transform, glm::vec3(batch.layout.scale));
            transform = glm::translate(transform, -pivot);
            placementInstances_.push_back({*batch.modelIndex, transform});
        }
    }
    if (terrainDetailsEnabled_) grassCoverage_.setDetailTrees(std::move(detailTrees));
}

void Renderer::loadPlacementLayout(const std::filesystem::path& path) {
    for (auto& layout : loadScenePlacements(path)) {
        std::optional<std::size_t> model;
        try {
            model = placementModel(layout.model);
        } catch (const std::exception& error) {
            const auto warning = "Placed model " + layout.model.string() + ": " + error.what();
            sceneResourceWarnings_.push_back(warning);
            std::cerr << "warning: " << warning << '\n';
        }
        placementBatches_.push_back({std::move(layout), model});
    }
    refreshPlacementInstances();
}

#ifndef VULKCORE_OHOS
std::vector<PlacementFootprint> Renderer::placementObstacles(std::optional<std::size_t> exclude) {
    std::vector<PlacementFootprint> occupied;
    for (std::size_t i = 0; i < placementBatches_.size(); ++i) {
        if (exclude && i == *exclude) continue;
        const auto& batch = placementBatches_[i];
        if (!batch.modelIndex) continue;
        const float radius = footprintRadius(forestModels_[*batch.modelIndex].bounds, batch.layout.scale);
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
    for (const auto& tree : forestInstances_) addBounds(forestModels_[tree.modelIndex].bounds, tree.transform);
    for (const auto& resource : document_.models) {
        if (resource.playerModel || !isSceneNodeRenderEnabled(resource.rootNodeId)) continue;
        const auto* node = findSceneNodeById(document_.mesh, resource.rootNodeId);
        if (node && node->hasBounds) {
            addBounds({node->boundsMinimum, node->boundsMaximum}, transformForSceneNode(resource.rootNodeId));
        }
    }
    return occupied;
}

void Renderer::selectPlacement(std::size_t index) {
    selectedPlacement_ = index;
    placementClick_ = PlacementClick::Select;
    placementInstanceIndex_ = 1;
    const auto& batch = placementBatches_[index].layout;
    placementCount_ = batch.count;
    placementRadius_ = batch.radius;
    placementScale_ = batch.scale;
    placementCenter_ = batch.center;
}

void Renderer::applyPlacement(glm::vec2 center, bool reroll) {
    if (!selectedPlacement_ || !terrainScene_) return;
    auto& selected = placementBatches_[*selectedPlacement_];
    if (!selected.modelIndex) return;
    auto next = selected.layout;
    next.center = center;
    next.count = std::clamp(placementCount_, 1, kMaxPlacementBatchSize);
    next.radius = std::clamp(placementRadius_, 0.0f, kMaxPlacementRadius);
    next.scale = std::clamp(placementScale_, kMinPlacementScale, kMaxPlacementScale);
    if (!std::isfinite(next.radius) || !std::isfinite(next.scale) ||
        !std::isfinite(center.x) || !std::isfinite(center.y) ||
        glm::any(glm::lessThan(center, groundPoint(terrainScene_->boundsMinimum()))) ||
        glm::any(glm::greaterThan(center, groundPoint(terrainScene_->boundsMaximum())))) {
        placementStatus_ = "Choose a center inside the terrain bounds.";
        return;
    }
    if (reroll) ++next.seed;
    std::size_t remaining = kMaxPlacedModels;
    for (std::size_t i = 0; i < placementBatches_.size(); ++i) {
        if (i != *selectedPlacement_) remaining -= placementBatches_[i].layout.instances.size();
    }
    if (remaining == 0) {
        placementStatus_ = "Scene placement limit reached.";
        return;
    }
    const auto requested = next.count;
    next.count = std::min(next.count, static_cast<int>(remaining));
    next.instances = scatterPlacement(next, footprintRadius(forestModels_[*selected.modelIndex].bounds, next.scale),
        placementObstacles(selectedPlacement_), [&](glm::vec2 point) { return terrainScene_->renderedHeightAtWorld(point); });
    next.count = requested;
    if (next.instances.empty()) {
        placementStatus_ = "No free ground here. Move the center, enlarge the radius, or use a smaller scale.";
        return;
    }
    selected.layout = std::move(next);
    placementStatus_ = "Placed " + std::to_string(selected.layout.instances.size()) + " / " + std::to_string(requested) + ".";
    if (selected.layout.instances.size() < static_cast<std::size_t>(requested)) {
        placementStatus_ += " Increase the radius to fit more models.";
    }
    selectPlacement(*selectedPlacement_);
    refreshPlacementInstances();
    editorDirty_ = true;
}

void Renderer::processPlacementImports() {
    if (placementImports_.empty()) return;
    if (!terrainEditorActive() || sceneEditTool_ != SceneEditTool::PlaceModels ||
        pendingSceneChange_ != EditorSceneChange::None) {
        placementImports_.clear();
        return;
    }
    const auto materialCount = document_.mesh.materials.size();
    for (auto it = placementImports_.begin(); it != placementImports_.end();) {
        if (!it->point) { ++it; continue; }
        try {
            if (placementBatches_.size() == kMaxPlacementBatches) throw std::runtime_error("Scene batch limit reached");
            PlacementBatch batch;
            batch.model = std::filesystem::canonical(it->path);
            batch.center = *it->point;
            batch.seed = static_cast<std::uint32_t>(placementBatches_.size() + 1);
            const auto model = placementModel(batch.model);
            batch.radius = std::min(kMaxPlacementRadius, std::max(batch.radius, footprintRadius(forestModels_[model].bounds, 1.0f) * 2.5f));
            placementBatches_.push_back({std::move(batch), model});
            selectPlacement(placementBatches_.size() - 1);
            applyPlacement(*it->point, false);
            editorDirty_ = true;
        } catch (const std::exception& error) {
            placementStatus_ = error.what();
        }
        it = placementImports_.erase(it);
    }
    if (document_.mesh.materials.size() != materialCount) rebuildSceneGeometryResources();
}

void Renderer::drawPlacementControls() {
    ImGui::SeparatorText("Place SBFRES Models");
    drawTerrainEditorViewControl();
    ImGui::TextWrapped("Drop a .sbfres or .bfres model on the terrain. Middle drag or Shift + left drag pans. Right drag orbits. Scroll zooms.");
    const auto name = [](const PlacementBatch& batch) {
        const auto bytes = batch.model.filename().u8string();
        return std::string(bytes.begin(), bytes.end());
    };
    if (ImGui::BeginCombo("Batch", selectedPlacement_ ? name(placementBatches_[*selectedPlacement_].layout).c_str() : "None")) {
        for (std::size_t i = 0; i < placementBatches_.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(name(placementBatches_[i].layout).c_str(), selectedPlacement_ == i)) selectPlacement(i);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (selectedPlacement_) {
        const auto& batch = placementBatches_[*selectedPlacement_];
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
            placementBatches_.erase(placementBatches_.begin() + *selectedPlacement_);
            selectedPlacement_.reset();
            placementClick_ = PlacementClick::Select;
            placementStatus_.clear();
            refreshPlacementInstances();
            editorDirty_ = true;
        }
    }
    if (!placementStatus_.empty()) ImGui::TextWrapped("%s", placementStatus_.c_str());
}

void Renderer::updatePlacementTool(const glm::mat4& clipFromScene, bool overScene) {
    for (auto it = placementImports_.begin(); it != placementImports_.end();) {
        if (it->point) { ++it; continue; }
        if (const auto hit = terrainHitAtScreen(clipFromScene, it->screen)) {
            it->point = groundPoint(*hit);
            ++it;
        } else {
            placementStatus_ = "Drop the model on visible terrain.";
            it = placementImports_.erase(it);
        }
    }
    if (overScene && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (const auto hit = terrainHitAtMouse(clipFromScene)) {
            const auto point = groundPoint(*hit);
            if (placementClick_ == PlacementClick::SetCenter) {
                applyPlacement(point, false);
            } else if (placementClick_ == PlacementClick::MoveInstance && selectedPlacement_) {
                auto& batch = placementBatches_[*selectedPlacement_];
                const auto index = static_cast<std::size_t>(placementInstanceIndex_ - 1);
                if (batch.modelIndex && index < batch.layout.instances.size()) {
                    const float radius = footprintRadius(forestModels_[*batch.modelIndex].bounds, batch.layout.scale);
                    auto occupied = placementObstacles(selectedPlacement_);
                    for (std::size_t i = 0; i < batch.layout.instances.size(); ++i) {
                        if (i != index) occupied.push_back({groundPoint(batch.layout.instances[i].position), radius});
                    }
                    const auto height = terrainScene_->renderedHeightAtWorld(point);
                    if (height && placementFits(point, radius, occupied)) {
                        batch.layout.instances[index].position = {point.x, *height, point.y};
                        if (batch.layout.count == 1) placementCenter_ = batch.layout.center = point;
                        refreshPlacementInstances();
                        editorDirty_ = true;
                        placementClick_ = PlacementClick::Select;
                        placementStatus_ = "Moved instance.";
                    } else {
                        placementStatus_ = "This position overlaps another model or has no ground.";
                    }
                }
            } else {
                float best = std::numeric_limits<float>::max();
                std::optional<std::pair<std::size_t, int>> closest;
                for (std::size_t b = 0; b < placementBatches_.size(); ++b) {
                    const auto& batch = placementBatches_[b];
                    if (!batch.modelIndex) continue;
                    const float radius = footprintRadius(forestModels_[*batch.modelIndex].bounds, batch.layout.scale);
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
        const auto height = terrainScene_->renderedHeightAtWorld(point);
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
    const auto& batch = placementBatches_[*selectedPlacement_];
    if (std::isfinite(placementCenter_.x) && std::isfinite(placementCenter_.y) && std::isfinite(placementRadius_) &&
        glm::all(glm::greaterThanEqual(placementCenter_, groundPoint(terrainScene_->boundsMinimum()))) &&
        glm::all(glm::lessThanEqual(placementCenter_, groundPoint(terrainScene_->boundsMaximum())))) {
        drawRing(placementCenter_, placementRadius_, IM_COL32(73, 217, 236, 220));
    }
    if (batch.modelIndex && static_cast<std::size_t>(placementInstanceIndex_) <= batch.layout.instances.size()) {
        drawRing(groundPoint(batch.layout.instances[placementInstanceIndex_ - 1].position),
            footprintRadius(forestModels_[*batch.modelIndex].bounds, batch.layout.scale), IM_COL32(255, 201, 92, 240));
    }
    draw->PopClipRect();
}
#endif

} // namespace VulkCore
