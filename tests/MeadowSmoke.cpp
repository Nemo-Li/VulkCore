#include "vulkcore/Terrain/Meadow.hpp"
#include "vulkcore/Terrain/MeadowDetails.hpp"
#include "vulkcore/Terrain/MeadowTrees.hpp"
#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Terrain/Grass.hpp"

#include <atomic>
#include <cmath>
#include <cstring>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace VulkCore;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void checkGround(const Meadow& recipe, const TerrainScene& terrain, const TerrainMeshData& mesh) {
    require(terrain.isMeadow() && terrain.tileCount() == 1 && terrain.grassTileCount() == 1,
            "Meadow must expose one ground and grass surface");
    require(mesh.vertices.size() == 1 + 52 * 144 && mesh.indices.size() == 14832 * 3 &&
            mesh.chunks.size() == 1 && mesh.chunks.front().indexCount == mesh.indices.size(),
            "Wrong radial mesh or collision range");
    require(mesh.vertices.front().position == glm::vec3(0, 10, 0) &&
            std::abs(terrain.boundsMaximum().x - 224.53852f) < 0.001f, "Wrong meadow origin or radius");
    require(!terrain.renderedHeightAtWorld({225, 0}) && !terrain.grassAtWorld({-168, -168}),
            "Terrain queries must stop at the edge of the disc");

    // land.ts at the clearing, rolling hills and far valley, with VulkCore's 10 m offset.
    require(recipe.height({18,-10}) == 10.0f &&
            std::abs(recipe.height({29,14}) - 10.415863f) < 0.0001f &&
            std::abs(recipe.height({-41.02f,-34.33f}) - 14.047278f) < 0.0001f &&
            std::abs(recipe.height({35,-136}) - 23.903223f) < 0.0001f &&
            std::abs(recipe.height({0,-136}) - 18.035687f) < 0.0001f,
            "Hill profile differs from the reference");
    for (const auto& v : mesh.vertices) {
        const glm::vec2 p(v.position.x, v.position.z);
        require(std::abs(recipe.height(p) - v.position.y) < 0.0001f &&
                std::abs(glm::length(v.normal) - 1.0f) < 0.0001f && v.normal.y > 0,
                "Invalid meadow elevation or ground normal");
    }
    // Test every sector, both halves of each quad and the wrap across the last ray.
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto& a = mesh.vertices.at(mesh.indices[i]).position;
        const auto& b = mesh.vertices.at(mesh.indices[i + 1]).position;
        const auto& c = mesh.vertices.at(mesh.indices[i + 2]).position;
        require(glm::cross(b - a, c - a).y > 0, "Inverted or degenerate ground triangle");
        const auto p = (a + b + c) / 3.0f;
        const auto surface = terrain.renderedHeightAtWorld({p.x, p.z});
        require(surface && std::abs(*surface - p.y) < 0.001f, "Height probe left its rendered triangle");
    }

    // Sample the actual unflipped, linear cover.png, including a bilinear soil edge.
    require(recipe.cover.width == 512 && recipe.cover.height == 512 && !recipe.cover.srgb &&
            recipe.cover.data.size() == 512 * 512 * 4, "Invalid meadow cover map");
    require(glm::distance(recipe.coverAt({4.75f, 3.875f}), glm::vec3(120,144,44) / 255.0f) < 0.0001f &&
            glm::distance(recipe.coverAt({70, -8}), glm::vec3(0, 0.55f, 0.7f)) < 0.0001f,
            "Incorrect cover sampling or outer turf");
    for (const auto p : {glm::vec2(0,0), glm::vec2(0.4f,18.15f), glm::vec2(0,8.4f), glm::vec2(7,-4)}) {
        require(recipe.trailEdge(p) < 0 && terrain.grassAtWorld(p).value().height == 0,
                "Grass covers the clearing, approach or side path");
    }
    const auto turf = terrain.grassAtWorld({2.5f, -12});
    require(turf && std::abs(turf->height - 0.808f) < 0.003f && turf->color.g > turf->color.r,
            "Grass height or color diverged from the cover map");
}

void checkGrass(const TerrainScene& terrain) {
    GrassCoverage grass;
    require(grass.update(terrain, {0.4f, 18.15f}) && grass.instances().size() == 20000 &&
            grass.ranges().size() == 2, "Missing meadow grass patches");
    const auto checkPatch = [&](const GrassDrawRange& range, GrassLod lod, unsigned first,
                                unsigned count, unsigned side, float span) {
        require(range.lod == lod && range.firstInstance == first && range.instanceCount == count,
                "Incorrect grass patch range");
        const float cell = span / side;
        for (unsigned i = 0; i < count; ++i) {
            const auto& tuft = grass.instances()[first + i].rootHeight;
            const unsigned k = (i * 7919) % (side * side);
            const glm::vec2 offset = glm::vec2(tuft) / cell - glm::vec2(k % side, k / side);
            require(offset.x >= -0.0001f && offset.y >= -0.0001f &&
                    offset.x <= 1.0001f && offset.y <= 1.0001f &&
                    tuft.z >= 0 && tuft.z <= 6.283186f && tuft.w >= 0 && tuft.w < 1,
                    "Tuft outside shuffled grid cell or invalid rotation and seed");
        }
    };
    checkPatch(grass.ranges()[0], GrassLod::NearMesh, 0, 11000, 105, 34);
    checkPatch(grass.ranges()[1], GrassLod::CrossCard, 11000, 9000, 95, 96);
    static_assert(kMeadowNearTuft.indexCount == 7 * 15 && kMeadowFarTuft.indexCount == 6 * 3);
    static_assert(sizeof(GrassInstance) == 56);
    const auto* upload = grass.instances().data();
    for (const auto p : {glm::vec2(0.4f,18.15f), glm::vec2(0.1f,7.9f), glm::vec2(-8,11), glm::vec2(135,-140)}) {
        require(!grass.update(terrain, p) && grass.instances().data() == upload,
                "Crossing cells or teleporting regenerated camera-relative grass");
    }
    GrassCoverage fresh;
    require(fresh.update(terrain, {-45, 15}) && fresh.instances().size() == grass.instances().size() &&
            std::memcmp(upload, fresh.instances().data(), grass.instances().size() * sizeof(GrassInstance)) == 0,
            "Grass must reproduce the same instance stream independently of camera position");
}

// Expected prototype draws from anime-meadow 2b8ebe1. Flowers share identical
// near/far placements, and each rock has a matching contact shadow.
struct Layer {
    const char* shader;
    unsigned instances;
    unsigned parts = 1;
    unsigned casters = 0;
    bool transparent = false;
};
constexpr Layer field[]{
    {"rock",312,24,18}, {"sprigs",9690}, {"hills",6500}, {"small",1865},
    {"flowers",3279}, {"discs",3279}, {"wings",17}, {"ranges",1}, {"woods",871},
    {"mist",1,1,0,true}, {"collar",312,24,0,true}, {"falls",1,1,0,true},
    {"birds",7,1,0,true}, {"glints",107,1,0,true}, {"drift",130,1,0,true}
};

void checkModels(const std::vector<Meadow::Model>& models, const std::vector<Meadow::Model>& repeat) {
    require(models.size() == std::size(field) + 1 && models.size() == repeat.size(),
            "Missing or inconsistent scenery layers");
    for (std::size_t i = 0; i < models.size(); ++i) {
        const auto& [mesh, transforms, solid] = models[i];
        const auto& other = repeat[i].mesh;
        require(!mesh.parts.empty() && mesh.hierarchy.hasBounds && transforms.size() == 1 &&
                transforms.front() == glm::mat4(1), "Invalid world-space batch");
        require(transforms == repeat[i].instances && solid == repeat[i].solidIndices &&
                mesh.indices == other.indices && mesh.vertices.size() == other.vertices.size() &&
                mesh.parts.size() == other.parts.size(), "Non-deterministic scenery layout");
        require((solid > 0) == (i == 0) && solid <= mesh.parts.front().indexCount && solid % 3 == 0,
                "Invalid trunk collision prefix");
        unsigned instances = 0, casters = 0;
        std::vector<bool> attributes(mesh.vertices.size());
        for (std::size_t j = 0; j < mesh.parts.size(); ++j) {
            const auto& part = mesh.parts[j];
            const auto& copy = other.parts[j];
            require(part.materialIndex < mesh.materials.size() &&
                    part.firstIndex == copy.firstIndex && part.indexCount == copy.indexCount &&
                    part.materialIndex == copy.materialIndex && part.castsShadow == copy.castsShadow &&
                    part.instances.first == copy.instances.first && part.instances.count == copy.instances.count,
                    "Invalid or unstable draw parameters");
            for (std::size_t lod = 0; lod <= part.lowerLods.size(); ++lod) {
                const auto range = part.indexRange(lod);
                require(range.indexCount && range.indexCount % 3 == 0 &&
                        std::size_t(range.firstIndex) + range.indexCount <= mesh.indices.size(),
                        "Invalid mesh draw range");
            }
            const auto [first, count] = part.instances;
            require(std::size_t(first) + count <= mesh.vertices.size(), "Invalid instance attribute range");
            for (std::size_t k = first; k < std::size_t(first) + count; ++k) {
                require(!attributes[k], "Overlapping instance ranges");
                attributes[k] = true;
                // The fourth GPU vec4 uses the integer skinning slot in the CPU vertex.
                float lanes[20];
                std::memcpy(lanes, &mesh.vertices[k], sizeof(lanes));
                for (float value : lanes) require(std::isfinite(value), "Invalid instance lane");
            }
            instances += count;
            casters += part.castsShadow;
        }
        if (i == 0) {
            require(mesh.parts.size() == 2 && mesh.materials.size() == 2 && casters == 2 &&
                    !mesh.parts[0].instances.count && mesh.parts[1].instances.count == 38264 &&
                    mesh.parts[1].indexCount == 6, "Incorrect wood or instanced foliage batch");
        } else {
            const auto& expected = field[i - 1];
            const auto& mat = mesh.materials.front();
            const auto shader = std::string("field_") + expected.shader;
            require(mesh.parts.size() == expected.parts && instances == expected.instances &&
                    casters == expected.casters, "Incorrect field instances or shadow casters");
            require(mat.shaderConfiguration.shader(ShaderStage::Vertex) == shader + ".vert" &&
                    mat.shaderConfiguration.shader(ShaderStage::Fragment) == shader + ".frag" &&
                    (mat.blendMode == MaterialData::BlendMode::AlphaBlend) == expected.transparent &&
                    mat.depthWrite != expected.transparent, "Incorrect field shader or transparency");
        }
        for (const auto index : mesh.indices)
            require(index < mesh.vertices.size() && !attributes[index], "Index references invalid or instance data");
        for (std::size_t j = 0; j < mesh.vertices.size(); ++j) {
            const auto& a = mesh.vertices[j];
            const auto& b = other.vertices[j];
            require(std::isfinite(glm::length(a.position)) && std::isfinite(glm::length(a.normal)) &&
                    std::isfinite(glm::length(a.texCoord)) && std::isfinite(glm::length(a.color)) &&
                    std::isfinite(glm::length(a.terrainMapping)) && std::isfinite(glm::length(a.boneWeights)),
                    "Non-finite geometry or instance attribute");
            require(a.position == b.position && a.normal == b.normal && a.texCoord == b.texCoord &&
                    a.color == b.color && a.terrainMapping == b.terrainMapping &&
                    a.boneIndices == b.boneIndices && a.boneWeights == b.boneWeights,
                    "Seeded vertex or instance data changed");
        }
    }
}

void checkTiledCollisions(const Meadow& recipe, const TerrainScene& terrain) {
    MeadowDetails field;
    const auto mesh = field.load(recipe, {0, 14});
    PhysicsWorld physics;
    const auto visit = [&](glm::vec2 player) {
        require(field.updateColliders(terrain, player), "expected a new collision cell");
        physics.updateTerrainProps(mesh, mesh.parts, field.colliders());
    };
    visit({0, 14});
    const glm::vec3 origin{9.4f, 14, 8.2f};
    const auto ray = [&] { return physics.raycastTerrain(origin, {0,-1,0}, 6); };
    const auto first = ray();
    require(first && std::abs(first->y - (10.0f + 0.69209f - 0.045f)) < 0.02f,
        "streamed boulder must use its visible triangles and sunk base");
    visit({8, 14});
    require(ray() == first, "collision discontinuity at anchor crossing");
    visit({500, 500});
    require(!ray(), "distant boulder collider not evicted");
    visit({0, 14});
    require(ray() == first, "restored boulder collision does not match");
}

void checkCollisions(TerrainMeshData& geometry, const std::vector<Meadow::Model>& models) {
    const auto ground = geometry.indices.size();
    Meadow::appendColliders(geometry, models);
    require(geometry.indices.size() > ground && geometry.chunks.size() > 1,
            "Scenery collision mesh missing");
    PhysicsWorld physics;
    physics.setTerrain(geometry);
    for (const auto& tree : MeadowTrees::clearingTrees) {
        const float x = static_cast<float>(tree.x), z = static_cast<float>(tree.z);
        const auto hit = physics.raycastTerrain({x,10.3f,z + 1}, {0,0,-1}, 2);
        require(hit && std::abs(hit->z - z) < 0.8f, "Missing clearing tree trunk collision");
    }
    // Heights where vertical rays cross the six original Near meshes at local x=z=0.
    constexpr float tops[]{0.69209f, 1.30488f, 0.86001f, 1.51903f, 0.96696f, 0.55834f};
    static_assert(std::size(tops) == std::size(MeadowTrees::rocks));
    for (std::size_t i = 0; i < std::size(tops); ++i) {
        const auto& rock = MeadowTrees::rocks[i];
        const auto hit = physics.raycastTerrain({float(rock.x), 14, float(rock.z)}, {0,-1,0}, 5);
        require(hit && std::abs(hit->y - 10 - tops[i]) < 0.01f, "Boulder collision differs from visible surface");
    }
    require(!physics.raycastTerrain({0.4f,11,18.15f}, {0,0,-1}, 21), "Blocked approach to clearing");
}
} // namespace

int main(int argc, char** argv) try {
    require(argc == 2, "Expected meadow recipe path");
    const auto recipe = Meadow::read(argv[1]);
    std::atomic<bool> cancelled{true};
    require(!TerrainScene::generateMeadow(recipe, &cancelled), "Cancellation ignored");
    const auto terrain = TerrainScene::generateMeadow(recipe);
    require(terrain != nullptr, "Meadow generation failed");
    auto geometry = terrain->buildMesh();
    checkGround(recipe, *terrain, geometry);
    checkGrass(*terrain);
    const auto models = recipe.populate(*terrain);
    checkModels(models, recipe.populate(*terrain));
    checkCollisions(geometry, models);
    checkTiledCollisions(recipe, *terrain);
    std::cout << "Meadow terrain, grass, deterministic scenery and collisions passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
