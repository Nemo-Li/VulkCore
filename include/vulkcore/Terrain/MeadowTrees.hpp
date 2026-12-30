#pragma once

#include "vulkcore/Terrain/Meadow.hpp"

#include <optional>
#include <string_view>

namespace VulkCore::MeadowTrees {

// The planting plan is shared by the tree, shrub, rock and flower generators.
struct Tree {
    double x, z, size, turn;
    int kind;
};
inline constexpr Tree clearingTrees[] = {
    {-12.6, -8.8, 1.05, 0.4, 0}, {12.4, -11.8, 1.15, 2.1, 1},
    {2.6, -21.0, 0.95, 4.0, 2}, {-16.8, 5.6, 1.12, 1.2, 4},
    {17.0, 4.2, 1.00, 5.2, 0}, {13.2, 16.4, 1.10, 3.3, 5},
    {-11.4, 17.6, 1.00, 0.9, 0}, {-8.2, -20.4, 0.86, 2.7, 3}
};

// Height above the trunk base and radius of the canopy used for shafts.
inline glm::vec2 crown(const Tree& tree) {
    constexpr glm::vec2 shapes[]{{5.3f,3.5f}, {5.3f,3.5f}, {5.3f,3.4f},
                                 {4.9f,2.2f}, {5.6f,2.0f}, {5.2f,1.9f}};
    return shapes[tree.kind] * float(tree.size);
}

// A meadow recipe also supplies individual, root-local meshes for a tiled world.
inline constexpr float farSprayShare = 0.16f;
inline constexpr std::string_view defaultGroup = "clearing_0";
inline bool isRecipe(const std::filesystem::path& file) { return file.filename() == "meadow.yml"; }
inline std::optional<size_t> groupIndex(std::string_view group) {
    constexpr std::string_view prefix = "clearing_";
    if (group.size() != prefix.size() + 1 || !group.starts_with(prefix)) return std::nullopt;
    const auto index = static_cast<size_t>(group.back() - '0');
    if (index >= std::size(clearingTrees)) return std::nullopt;
    return index;
}
MeshData treeMesh(const Meadow& recipe, size_t index);

// Each shrub has its own root-local range of sprays and may also have stems.
struct Shrub {
    glm::vec2 center;
    float radius;
    std::size_t leaves;
    std::optional<std::size_t> stems;
};
std::vector<Shrub> appendShrubPrototypes(MeshData& mesh, const Meadow& recipe);

struct Boulder {
    double x, z, r, h, turn;
    int kind;
};
inline constexpr Boulder rocks[] = {
    {9.4, 8.2, 1.5, 0.75, 0.5, 0}, {11.9, 6.4, 1.9, 1.45, 2.2, 1},
    {-10.4, 0.6, 1.6, 0.90, 4.1, 0}, {-14.6, -14.6, 2.3, 1.60, 1.3, 1},
    {7.2, -13.6, 1.7, 1.05, 3.0, 0}, {-5.6, 14.2, 1.4, 0.60, 5.4, 0}
};

double soilAt(double x, double z); // positive inside exposed soil

// One model with solid trunks, decorative branches, and an instanced leaf quad.
void append(std::vector<Meadow::Model>& models, const Meadow& recipe,
            const std::filesystem::path& leafAtlas);

} // namespace VulkCore::MeadowTrees
