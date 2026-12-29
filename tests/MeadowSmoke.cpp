#include "vulkcore/Terrain/Meadow.hpp"

#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Terrain/Grass.hpp"
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void checkGrassMovement(const VulkCore::TerrainScene& terrain, const VulkCore::Meadow& recipe) {
    using namespace VulkCore;
    static_assert(sizeof(GrassInstance) == 56);
    const GrassCoverMask mask(Meadow::maskSize, Meadow::maskSize, recipe.bladeMask());
    GrassCoverage moving;
    moving.setCoverMask(mask);
    moving.setTerrainDetails({});
    const auto compare = [&](const auto& instances, const auto& ranges) {
        require(instances.size() == moving.instances().size() &&
                (instances.empty() || std::memcmp(instances.data(), moving.instances().data(),
                    instances.size() * sizeof(GrassInstance)) == 0), "Grass instance stream changed");
        require(ranges.size() == moving.ranges().size(), "Grass range count changed");
        for (std::size_t i = 0; i < ranges.size(); ++i) {
            const auto& a = ranges[i];
            const auto& b = moving.ranges()[i];
            require(a.lod == b.lod && a.firstInstance == b.firstInstance && a.instanceCount == b.instanceCount &&
                    a.minimum == b.minimum && a.maximum == b.maximum, "Grass range differs from fresh generation");
        }
    };
    const auto cross = [&](glm::vec2 center, const GrassCoverMask& cover) {
        GrassCoverage fresh;
        fresh.setCoverMask(cover);
        fresh.setTerrainDetails({});
        require(moving.update(terrain, center) && fresh.update(terrain, center), "Missing grass update");
        compare(fresh.instances(), fresh.ranges());
    };

    // Approach a 4 m grid boundary in walking steps, then stop just short of it.
    require(moving.update(terrain, {1,11.96f}) && !moving.instances().empty(), "Missing initial meadow grass");
    {
        const auto instances = moving.instances();
        const auto ranges = moving.ranges();
        for (int i = 1; i <= 98; ++i)
            require(!moving.update(terrain, {1,11.96f - 0.04f * i}), "Grass switched before crossing");
        compare(instances, ranges);
        for (int i = 0; i < 30; ++i)
            require(!moving.update(terrain, {1,8.04f}), "Stopped camera changed grass");
        compare(instances, ranges);
        const auto prediction = moving.pendingGeneration();
        const auto staged = moving.pendingInstances();
        require(prediction && prediction != moving.activeGeneration() && !staged.empty(),
                "No distinct grass prediction before crossing");
        cross({1,7.96f}, mask);
        require(!moving.pendingGeneration() && moving.activeGeneration() == prediction &&
                moving.instances().size() == staged.size() && moving.instances().data() == staged.data(),
                "Predicted grass was not published unchanged");
        // Reverse and cross before the new prediction can finish.
        require(!moving.update(terrain, {1,6.5f}) && !moving.update(terrain, {1,7.96f}) &&
                moving.update(terrain, {1,8.04f}), "Reverse crossing failed");
        compare(instances, ranges);
    }
    require(!moving.update(terrain, {0.0002f,10.8f}) &&
            !moving.update(terrain, {-0.0002f,10.7f}) &&
            !moving.update(terrain, {-0.0002f,10.7f}),
            "Grazing a grid line caused unnecessary grass rebuilds");
    cross({-0.05f,10.7f}, mask);
    require(!moving.update(terrain, {-0.05f,11.9f}), "Grass changed before teleport");
    const auto abandoned = moving.pendingGeneration();
    cross({-189,-191.9f}, mask);
    require(abandoned && moving.activeGeneration() != abandoned, "Teleport reused an unrelated grass prediction");
    require(!moving.update(terrain, {-189,-188.1f}), "Grass changed before invalidation");
    const GrassCoverMask dark(1, 1, {127});
    moving.setCoverMask(dark);
    cross({-189,-187.9f}, dark);
}

struct LeafCover {
    unsigned cards = 0;
    float area = 0;
};

LeafCover checkLeafCards(const VulkCore::MeshData& mesh, VulkCore::MeshIndexRange range) {
    // Weight card area by the part of each atlas cell that survives alpha testing.
    const auto& mat = mesh.materials.front();
    const auto& mask = mat.embeddedTexture;
    constexpr unsigned grid = 3;
    require(mask.width == mask.height && mask.width % grid == 0, "Invalid leaf atlas grid");
    const unsigned side = mask.width / grid;
    unsigned covered[grid][grid]{};
    for (unsigned y = 0; y < mask.height; ++y) {
        for (unsigned x = 0; x < mask.width; ++x) {
            if (mask.data[(y * mask.width + x) * 4 + 3] >= 255 * mat.alphaCutoff) {
                ++covered[y / side][x / side];
            }
        }
    }
    const auto cell = [](const auto& v) {
        return glm::vec2(v.terrainMapping) * float(grid);
    };
    const auto offset = [](const auto& v) {
        return glm::vec2(v.terrainMapping.z, v.terrainMapping.w);
    };
    LeafCover cover;
    const auto end = range.firstIndex + range.indexCount;
    for (auto i = range.firstIndex; i < end; i += 3) {
        const auto& a = mesh.vertices[mesh.indices[i]];
        if (a.color.a <= 0) continue;
        require(a.color.a > 0.8f, "Opaque foliage shell obscures cutouts");
        require(i + 6 <= end, "Truncated leaf card");
        const float radius = glm::length(offset(a));
        const auto& bounds = mesh.hierarchy;
        require(radius > 0 && glm::all(glm::greaterThanEqual(a.position - radius, bounds.boundsMinimum)) &&
                glm::all(glm::lessThanEqual(a.position + radius, bounds.boundsMaximum)), "Leaf outside bounds");
        for (unsigned j = 1; j < 6; ++j) {
            const auto& v = mesh.vertices[mesh.indices[i + j]];
            require(v.position == a.position && v.normal == a.normal && v.texCoord == a.texCoord &&
                    v.color == a.color, "Leaf corners must share one anchor, normal, wind and shade");
        }
        const auto& b = mesh.vertices[mesh.indices[i + 1]];
        const auto& c = mesh.vertices[mesh.indices[i + 2]];
        const auto& d = mesh.vertices[mesh.indices[i + 5]];
        require(offset(a) == -offset(c) && offset(b) == -offset(d) &&
                std::abs(glm::dot(offset(a), offset(b))) < 1e-5f &&
                std::abs(glm::length(offset(b)) - radius) < 1e-5f, "Distorted leaf card");
        const auto origin = glm::round(cell(a));
        require(origin.x >= 0 && origin.x < grid && origin.y >= 0 && origin.y < grid &&
                glm::length(cell(a) - origin) < 1e-5f &&
                glm::length(cell(b) - origin - glm::vec2(1,0)) < 1e-5f &&
                glm::length(cell(c) - origin - glm::vec2(1,1)) < 1e-5f &&
                glm::length(cell(d) - origin - glm::vec2(0,1)) < 1e-5f &&
                mesh.indices[i + 3] == mesh.indices[i] && mesh.indices[i + 4] == mesh.indices[i + 2],
                "Leaf triangles must cover one complete atlas cell");
        const float coverage = float(covered[unsigned(origin.y)][unsigned(origin.x)]) / (side * side);
        require(coverage > 0.15f && coverage < 0.75f, "Empty or solid leaf cutout");
        cover.area += 2 * radius * radius * coverage;
        ++cover.cards;
        i += 3;
    }
    require(cover.cards > 0, "LOD dropped every leaf card");
    return cover;
}
}

int main(int argc, char** argv) try {
    using namespace VulkCore;
    require(argc == 2, "Expected meadow recipe path");
    const auto recipe = Meadow::read(argv[1]);
    std::atomic<bool> cancelled{true};
    require(!TerrainScene::generateMeadow(recipe, &cancelled), "Cancellation ignored");
    const auto terrain = TerrainScene::generateMeadow(recipe);
    require(terrain && terrain->isMeadow() && terrain->tileCount() == 16 && terrain->grassTileCount() == 16,
            "Missing meadow or tiles");
    for (glm::vec2 p : {glm::vec2(0,9.5f), glm::vec2(0,0), glm::vec2(7,-4)}) {
        require(recipe.trailEdge(p) < 0 && terrain->grassAtWorld(p).value().height < 0.08f,
                "Grass inside approach, clearing or side path");
    }
    require(terrain->grassAtWorld({6,0}).value().height > 0, "No grass alongside trail");
    const auto elevation = [&](float x, float z) {
        return terrain->renderedHeightAtWorld({x,z}).value();
    };
    require(elevation(35,-136) > 43 && elevation(0,-136) < 20,
            "Missing high shelf or open valley");
    require(elevation(37.5f,-127) - elevation(37.5f,-123) > 16,
            "Waterfall no longer follows a steep cliff");
    require(!terrain->renderedHeightAtWorld({200,0}), "Out-of-bounds height");
    for (int i = -96; i <= 96; i += 96) {
        for (int j = -180; j <= 180; j += 10) {
            require(std::abs(elevation(i - 0.001f,j) - elevation(i + 0.001f,j)) < 0.04f, "X seam");
            require(std::abs(elevation(j,i - 0.001f) - elevation(j,i + 0.001f)) < 0.04f, "Z seam");
        }
    }
    checkGrassMovement(*terrain, recipe);
    const auto models = recipe.populate(*terrain);
    const auto repeat = recipe.populate(*terrain);
    require(!models.empty() && models.size() == repeat.size(), "Missing scenery");
    std::size_t count = 0;
    unsigned treeTypes = 0;
    bool foundRock = false;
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
            require(!mask.srgb && mask.data == repeat[i].mesh.materials.front().embeddedTexture.data,
                    "Expected a deterministic linear leaf mask");
            for (std::size_t p = 0; p < mask.data.size(); p += 4) {
                require(mask.data[p] <= mask.data[p + 3], "Leaf colour bleeding into transparent texel");
            }
            if (solidIndices && !instances.empty()) {
                ++treeTypes;
                require(solidIndices < part.indexCount, "Tree collider includes its canopy");
                for (unsigned j = 0; j < solidIndices; ++j) {
                    require(mesh.vertices[mesh.indices[j]].color.a == 0, "Leaf in trunk collider");
                }
            }
        }
        if (rock) {
            require(solidIndices == part.indexCount, "Rock collision must use only the full mesh");
            foundRock = true;
        }
        LeafCover previous;
        for (int lod = 0; lod < 3; ++lod) {
            const auto range = part.indexRange(lod);
            require(range.indexCount && range.indexCount % 3 == 0 &&
                    range.firstIndex + range.indexCount <= mesh.indices.size(), "Invalid LOD");
            if (foliage) {
                const auto cover = checkLeafCards(mesh, range);
                if (lod) {
                    require(cover.cards < previous.cards &&
                            cover.area / cover.cards > previous.area / previous.cards,
                            "Reduced LOD should compensate with larger sprays");
                    require(cover.area > previous.area * 0.47f && cover.area < previous.area * 1.35f,
                            "Foliage coverage changed abruptly between LODs");
                }
                previous = cover;
            }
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
    require(treeTypes >= 6 && foundRock && count > 100, "Insufficient tree variety or scenery");
    auto geometry = terrain->buildMesh();
    Meadow::appendColliders(geometry, models);
    PhysicsWorld physics;
    physics.setTerrain(geometry);
    const auto tree = physics.raycastTerrain({-8.6f, 11.1f, -9}, {0,0,-1}, 3);
    require(tree && tree->z > -11.0f, "Tree trunk not solid");
    auto top = physics.raycastTerrain({-3.7f, 15, -6.2f}, {0,-1,0}, 8);
    require(top && top->y > terrain->renderedHeightAtWorld({-3.7f,-6.2f}).value() + 0.4f,
            "Missing boulder collision");
    require(!physics.raycastTerrain({0,11,9.5f}, {0,0,-1}, 12.5f), "Blocked approach to clearing");
    std::cout << "Meadow: " << count << " deterministic transforms, seams and LODs verified\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
