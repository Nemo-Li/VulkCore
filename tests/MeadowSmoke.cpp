#include "vulkcore/Terrain/Meadow.hpp"

#include "vulkcore/Physics/PhysicsWorld.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
}

int main(int argc, char** argv) try {
    using namespace VulkCore;
    require(argc == 2, "Expected meadow recipe path");
    const auto recipe = Meadow::read(argv[1]);
    std::atomic<bool> cancelled{true};
    require(!TerrainScene::generateMeadow(recipe, &cancelled), "Cancellation ignored");
    const auto terrain = TerrainScene::generateMeadow(recipe);
    require(terrain && terrain->tileCount() == 16 && terrain->grassTileCount() == 16, "Missing tiles");
    require(terrain->grassAtWorld({0,0}).value().height == 0, "Trail should be clear at spawn");
    require(terrain->grassAtWorld({6,0}).value().height > 0, "No grass alongside trail");
    require(!terrain->renderedHeightAtWorld({200,0}), "Out-of-bounds height");
    for (int i = -96; i <= 96; i += 96) {
        for (int j = -180; j <= 180; j += 10) {
            const auto height = [&](float x, float z) {
                return terrain->renderedHeightAtWorld({x,z}).value();
            };
            require(std::abs(height(i - 0.001f,j) - height(i + 0.001f,j)) < 0.04f, "X seam");
            require(std::abs(height(j,i - 0.001f) - height(j,i + 0.001f)) < 0.04f, "Z seam");
        }
    }
    const auto models = recipe.populate(*terrain);
    const auto repeat = recipe.populate(*terrain);
    require(!models.empty() && models.size() == repeat.size(), "Missing scenery");
    std::size_t count = 0;
    bool foundFoliage = false, foundRock = false;
    for (std::size_t i = 0; i < models.size(); ++i) {
        const auto& [mesh, instances, solidIndices] = models[i];
        require(solidIndices <= mesh.indices.size() && solidIndices % 3 == 0, "Invalid collider range");
        require(instances == repeat[i].instances && mesh.indices == repeat[i].mesh.indices,
                "Identical seed must reproduce geometry and placement");
        require(mesh.parts.size() == 1 && mesh.materials.size() == 1 && mesh.hierarchy.hasBounds,
                "Invalid prototype");
        for (auto index : mesh.indices) require(index < mesh.vertices.size(), "Invalid vertex index");
        bool foliage = false, rock = false;
        for (const auto& v : mesh.vertices) {
            require(std::isfinite(glm::length(v.position)) && std::abs(glm::length(v.normal) - 1) < 0.001f,
                    "Invalid position or normal");
            rock |= v.color.a < 0;
            if (v.color.a > 0.8f) {
                foliage = true;
                const auto uv = v.terrainMapping;
                require(uv.x >= 0 && uv.x <= 1 && uv.y >= 0 && uv.y <= 1, "Invalid leaf UV");
            }
        }
        const auto& part = mesh.parts.front();
        if (foliage) {
            const auto& material = mesh.materials.front();
            const auto& mask = material.embeddedTexture;
            require(!mask.empty() && mask.data.size() == mask.width * mask.height * 4 &&
                    material.alphaCutoff > 0 && material.alphaCutoff < 1, "Missing foliage cutout");
            const auto center = (mask.width * (mask.height / 2) + mask.width / 2) * 4;
            require(mask.data[3] == 0 && mask.data[center + 3] == 255, "Invalid leaf or branch shadow");
            foundFoliage = true;
        }
        if (rock) {
            require(solidIndices == part.indexCount, "Rock collision must use only the full mesh");
            foundRock = true;
        }
        for (int lod = 0; lod < 3; ++lod) {
            const auto range = part.indexRange(lod);
            require(range.indexCount && range.indexCount % 3 == 0 &&
                    range.firstIndex + range.indexCount <= mesh.indices.size(), "Invalid LOD");
            if (lod && (foliage || rock)) {
                require(range.indexCount < part.indexRange(lod - 1).indexCount, "LOD did not simplify");
            }
        }
        for (const auto& transform : instances) {
            const auto p = transform[3];
            require(std::abs(terrain->renderedHeightAtWorld({p.x,p.z}).value() - p.y) < 0.001f,
                    "Scenery root does not touch terrain");
        }
        count += instances.size();
    }
    require(foundFoliage && foundRock && count > 100, "Insufficient scenery");
    auto geometry = terrain->buildMesh();
    Meadow::appendColliders(geometry, models);
    PhysicsWorld physics;
    physics.setTerrain(geometry);
    const auto tree = physics.raycastTerrain({-8.6f, 11.1f, -9}, {0,0,-1}, 3);
    require(tree && tree->z > -11.0f, "Tree trunk not solid");
    auto top = physics.raycastTerrain({-3.7f, 15, -6.2f}, {0,-1,0}, 8);
    require(top && top->y > terrain->renderedHeightAtWorld({-3.7f,-6.2f}).value() + 0.4f,
            "Missing boulder collision");
    require(!physics.raycastTerrain({0,11,0}, {0,0,-1}, 3), "Blocked spawn");
    std::cout << "Meadow: " << count << " deterministic transforms, seams and LODs verified\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
