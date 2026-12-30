#include "vulkcore/Renderer/Renderer.hpp"
#include "RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <glm/gtc/matrix_transform.hpp>

#include "vulkcore/Terrain/Terrain.hpp"
#include "vulkcore/Terrain/MeadowTrees.hpp"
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

} // namespace

std::size_t Renderer::placementModel(const std::filesystem::path& path) {
    const auto resolved = std::filesystem::canonical(path);
    if (const auto existing = placementModels_.find(resolved); existing != placementModels_.end()) {
        return existing->second;
    }
    if (MeadowTrees::isRecipe(resolved)) return meadowTreeModel(resolved, MeadowTrees::defaultGroup);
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
    terrainCrowns_.clear();
    std::vector<TerrainDetailTree> detailTrees;
    std::vector<GrassInstance> billboards;
    const auto addDetailTree = [&](glm::vec3 root, const ForestModel& model, float scale) {
        if (model.billboard) {
            const auto [tile, height] = *model.billboard;
            billboards.push_back({{root, height * scale}, {0, 1, 0, 0},
                {kTreeBillboardDistance, static_cast<float>(tile), 0, 0.5f}});
        }
        const glm::vec3 extent = model.bounds.maximum - model.bounds.minimum;
        const float radius = (model.meadowCrown ? model.meadowCrown->y :
            0.5f * std::max(extent.x, extent.z)) * scale;
        const float height = (model.meadowCrown ? model.meadowCrown->x : extent.y * 0.68f) * scale;
        if (terrainDetailsEnabled_) {
            auto& tree = detailTrees.emplace_back(TerrainDetailTree{root, std::clamp(radius, 0.6f, 8.0f), height});
            // Match falling leaves to the actual crown. The fifth vec4 in a
            // meadow spray is its linear RGB tint and seed (field_foliage.vert).
            if (model.meadowCrown) {
                for (const auto& part : model.parts) {
                    if (!part.instances.count) continue;
                    tree.leafTint = glm::vec3(session_.document_.mesh.vertices.at(part.instances.first).boneWeights);
                    break;
                }
            }
        }
        if (terrainMeadowShading_ && radius > 0.5f) {
            terrainCrowns_.emplace_back(root + glm::vec3(0, height, 0), model.meadowCrown ? radius : radius * 0.84f);
        }
    };
    if (terrainDetailsEnabled_ || terrainMeadowShading_) {
        for (const auto& tree : forestInstances_) {
            addDetailTree(glm::vec3(tree.transform[3]), forestModels_[tree.modelIndex],
                glm::length(glm::vec3(tree.transform[0])));
        }
    }
    for (const auto& batch : session_.placementBatches_) {
        if (!batch.modelIndex) continue;
        const auto& model = forestModels_[*batch.modelIndex];
        const auto& bounds = model.bounds;
        const glm::vec3 pivot((bounds.minimum.x + bounds.maximum.x) * 0.5f, bounds.minimum.y,
            (bounds.minimum.z + bounds.maximum.z) * 0.5f);
        const auto modelName = batch.layout.model.stem().string();
        const bool isTree = (terrainDetailsEnabled_ || terrainMeadowShading_) &&
            (model.meadowCrown || modelName.starts_with("Obj_Tree"));
        for (const auto& instance : batch.layout.instances) {
            if (isTree) addDetailTree(instance.position, model, batch.layout.scale);
            auto transform = glm::translate(glm::mat4(1.0f), instance.position);
            transform = glm::rotate(transform, instance.yaw, glm::vec3(0, 1, 0));
            transform = glm::scale(transform, glm::vec3(batch.layout.scale));
            // Meadow vertices already use the trunk base as origin. Bounds
            // include below-ground roots and wind padding, not a placement pivot.
            if (!model.meadowCrown) transform = glm::translate(transform, -pivot);
            placementInstances_.push_back({*batch.modelIndex, transform});
        }
    }
    if (meadowDetailModel_) meadowDetails_.setTrees(detailTrees);
    grassCoverage_.setTreeBillboards(std::move(billboards));
    if (terrainDetailsEnabled_) grassCoverage_.setDetailTrees(std::move(detailTrees));
}

void Renderer::loadPlacementLayout(const std::filesystem::path& path) {
    for (auto& layout : loadScenePlacements(path)) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(layout.model, ec)) {
            const auto warning = "Skipping unavailable placed model: " + layout.model.string();
            sceneResourceWarnings_.push_back(warning);
            std::cerr << "warning: " << warning << '\n';
            // Preserve the layout for editing and saving even without a renderable model.
            session_.placementBatches_.push_back({std::move(layout), std::nullopt});
            continue;
        }
        std::optional<std::size_t> model;
        try {
            model = placementModel(layout.model);
        } catch (const std::exception& error) {
            const auto warning = "Placed model " + layout.model.string() + ": " + error.what();
            sceneResourceWarnings_.push_back(warning);
            std::cerr << "warning: " << warning << '\n';
        }
        session_.placementBatches_.push_back({std::move(layout), model});
    }
    refreshPlacementInstances();
}

} // namespace VulkCore
