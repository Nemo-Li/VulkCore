#include "vulkcore/Terrain/MeadowTrees.hpp"

#include <array>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <set>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}

int main(int argc, char** argv) try {
    using namespace VulkCore;
    require(argc == 2, "Expected meadow recipe path");
    const auto recipe = Meadow::read(argv[1]);
    std::vector<Meadow::Model> models;
    MeadowTrees::append(models, recipe, recipe.directory / "leaves.png");
    require(models.size() == 1, "Expected one forest model");
    const auto& [mesh, transforms, solid] = models.front();
    require(transforms.size() == 1 && transforms.front() == glm::mat4(1), "Invalid forest transform");
    require(mesh.materials.size() == 2 && mesh.parts.size() == 2, "Expected wood and foliage batches");
    const auto& wood = mesh.parts[0];
    const auto& leaves = mesh.parts[1];
    const auto [first, count] = leaves.instances;
    require(wood.materialIndex == 0 && leaves.materialIndex == 1 &&
            mesh.materials[1].texturePath.filename() == "leaves.png" &&
            mesh.materials[1].alphaCutoff == 0.45f, "Invalid leaf atlas");
    require(solid == 31752 && wood.indexCount == 132846 && leaves.firstIndex == wood.indexCount &&
            leaves.indexCount == 6 && first == 32117 + 4 && count == 38264 &&
            first + count == mesh.vertices.size() && mesh.indices.size() == leaves.firstIndex + 6,
            "Reference wood and spray topology changed");
    for (size_t i = 0; i < wood.indexCount; ++i)
        require(mesh.indices[i] < first - 4, "Wood index points to a spray");
    for (size_t i = leaves.firstIndex; i < mesh.indices.size(); ++i)
        require(mesh.indices[i] < first && mesh.indices[i] >= first - 4, "Invalid leaf quad index");

    // Reference data from anime-meadow 2b8ebe1, translated to the engine's +10 m datum.
    const auto& bark = mesh.vertices.front();
    require(glm::length(bark.position - glm::vec3(bark.boneWeights) -
                        glm::vec3(0.427450f, -0.478453f, -0.001758f)) < 1e-5f &&
            glm::length(bark.normal - glm::vec3(0.821550f, 0.569052f, 0.035157f)) < 1e-5f &&
            std::abs(bark.color.b - 33.687828f) < 1e-5f, "Trunk cross-section or grain changed");
    std::set<std::pair<float, float>> roots, trunks;
    for (size_t i = 0; i < solid; ++i) {
        const auto& v = mesh.vertices[mesh.indices[i]];
        trunks.emplace(v.boneWeights.x, v.boneWeights.z);
    }
    require(trunks.size() == 143, "Unexpected number of collidable trees");
    for (size_t i = 0; i < first - 4; ++i) {
        const auto& v = mesh.vertices[i];
        require(std::isfinite(glm::length(v.position)) && std::abs(glm::length(v.normal) - 1) < 0.0001f,
                "Invalid wood position or normal");
    }

    constexpr std::array<unsigned, 8> expected{901,850,783,1468,897,595,898,538};
    std::array<unsigned, 8> byTree{};
    unsigned hill = 0, shrubs = 0;
    for (size_t i = 0; i < count; ++i) {
        std::array<glm::vec4, 5> record;
        std::memcpy(record.data(), &mesh.vertices[first + i], sizeof(record));
        const auto& [root, mass, spray, skin, paint] = record;
        if (i == 0) {
            require(glm::length(mass - glm::vec4(0.747518f,5.555f,-0.899176f,0.609617f)) < 1e-5f &&
                    glm::length(spray - glm::vec4(-0.815553f,0.507536f,0.262975f,1.109532f)) < 1e-5f &&
                    glm::length(skin - glm::vec4(-0.876384f,0.439241f,-0.197529f,0.175149f)) < 1e-5f &&
                    glm::length(paint - glm::vec4(0.167839f,0.286962f,0.018253f,0.190125f)) < 1e-5f,
                    "First birch spray geometry, self-shading or color changed");
        }
        if (roots.emplace(root.x, root.z).second)
            require(std::abs(recipe.height({root.x, root.z}) - root.y) < 0.0001f, "Floating plant");
        const glm::vec3 center = glm::vec3(root) + glm::vec3(mass) + glm::vec3(spray);
        const float radius = spray.w * 0.92f;
        require(glm::all(glm::greaterThanEqual(center - radius, mesh.hierarchy.boundsMinimum)) &&
                glm::all(glm::lessThanEqual(center + radius, mesh.hierarchy.boundsMaximum)),
                "Leaf outside culling bounds");
        require(std::abs(glm::length(glm::vec3(skin)) - 1) < 1e-4f && root.w > 0 && spray.w > 0 &&
                skin.w >= 0 && skin.w <= 1 && paint.w >= 0 && paint.w <= 1, "Invalid spray attributes");
        if (!trunks.contains({root.x, root.z})) {
            ++shrubs;
        } else if (std::hypot(root.x, root.z) >= 31) {
            ++hill;
        } else {
            for (size_t j = 0; j < byTree.size(); ++j) {
                const auto& t = MeadowTrees::clearingTrees[j];
                if (root.x == float(t.x) && root.z == float(t.z)) ++byTree[j];
            }
        }
    }
    require(roots.size() == 326 && byTree == expected && hill == 20650 && shrubs == 10684,
            "Plant layout or per-tree spray count differs from reference");
    for (const size_t index : {0u, 1u, 7u}) {
        const auto single = MeadowTrees::treeMesh(recipe, index);
        require(single.parts.size() == 2 && single.materials.size() == 2 &&
            single.materials[0].shaderConfiguration.shader(ShaderStage::Vertex) == "shader_meadow.vert" &&
            single.materials[1].shaderConfiguration.shader(ShaderStage::Vertex) == "field_foliage.vert" &&
            single.materials[1].texturePath == recipe.directory / "leaves.png",
            "Tiled trees must share the meadow bark, foliage and leaf atlas");
        const auto sprays = single.parts[1].instances;
        require(sprays.count == expected[index] && sprays.first + sprays.count == single.vertices.size(),
            "A standalone crown must reproduce the clearing tree's sprays");
        const auto& trunk = single.vertices.front();
        require(glm::vec3(trunk.boneWeights) == glm::vec3(0), "Standalone trunk has a baked world offset");
        std::array<glm::vec4, 5> record;
        std::memcpy(record.data(), &single.vertices[sprays.first], sizeof(record));
        require(glm::vec3(record[0]) == glm::vec3(0) && record[0].w > 0, "Standalone leaves must pivot with the trunk");
        const auto& tree = MeadowTrees::clearingTrees[index];
        bool match = false;
        for (size_t i = 0; i < count; ++i) {
            std::array<glm::vec4, 5> reference;
            std::memcpy(reference.data(), &mesh.vertices[first + i], sizeof(reference));
            if (reference[0].x == float(tree.x) && reference[0].z == float(tree.z) &&
                std::equal(record.begin() + 1, record.end(), reference.begin() + 1)) {
                match = true;
                break;
            }
        }
        require(match, "Standalone leaf geometry and paint must come from the original crown");
    }
    require(!MeadowTrees::groupIndex("clearing_8") && !MeadowTrees::groupIndex("other"),
        "Invalid reference tree index");
    std::cout << trunks.size() << " trees, " << roots.size() - trunks.size() << " shrubs, "
              << first - 4 << " wood vertices, " << count << " sprays\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
