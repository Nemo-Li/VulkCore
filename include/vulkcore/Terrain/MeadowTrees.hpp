#pragma once

#include "vulkcore/Terrain/Meadow.hpp"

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
