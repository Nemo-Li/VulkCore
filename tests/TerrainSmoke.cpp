#include "vulkcore/Renderer/Frustum.hpp"
#include "vulkcore/Terrain/CliffMaterial.hpp"
#include "vulkcore/Terrain/Grass.hpp"
#include "vulkcore/Terrain/MeadowDetails.hpp"
#include <cstring>
#include "vulkcore/Terrain/RoadLayout.hpp"
#include "vulkcore/Terrain/Terrain.hpp"
#include "vulkcore/Utils/SbfresLoader.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

struct Fixture {
    std::filesystem::path root = std::filesystem::temp_directory_path() /
        ("vulkcore-terrain-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));

    ~Fixture() {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }

    void create(bool missingCorner, bool mixedLod = false) const {
        const std::size_t count = mixedLod ? 2 : (missingCorner ? 3 : 4);
        constexpr std::size_t lookup = 0x4c;
        const std::size_t entries = lookup + count * 4;
        std::vector<char> tscb(entries + count * 0x40, 0);
        const auto u32 = [&](std::size_t offset, std::uint32_t value) {
            for (int byte = 0; byte < 4; ++byte) {
                tscb[offset + byte] = static_cast<char>(value >> (24 - byte * 8));
            }
        };
        const auto f32 = [&](std::size_t offset, float value) {
            u32(offset, std::bit_cast<std::uint32_t>(value));
        };
        std::copy_n("TSCB", 4, tscb.begin());
        u32(0x04, 0x0a000000);
        u32(0x08, 1);
        f32(0x10, 500.0f);
        f32(0x14, 800.0f);
        u32(0x18, 1);
        u32(0x1c, static_cast<std::uint32_t>(count));
        f32(0x28, 32.0f);
        u32(0x30, lookup - 0x30);
        u32(0x34, 4); // Material lookup points at the record at 0x38.
        f32(0x3c, 1.0f);
        f32(0x40, 1.0f);
        f32(0x48, 1.0f);
        const auto directory = root / "terrain" / "5400000000.hght";
        std::filesystem::create_directories(directory);
        for (std::size_t tile = 0; tile < count; ++tile) {
            const std::size_t entry = entries + tile * 0x40;
            u32(lookup + tile * 4, static_cast<std::uint32_t>(entry - lookup - tile * 4));
            const int tileX = static_cast<int>(tile % 2);
            const int tileZ = static_cast<int>(tile / 2);
            f32(entry, mixedLod && tile == 1 ? 0.5f : 1.0f + tileX * 2.0f);
            f32(entry + 4, mixedLod && tile == 1 ? 0.5f : 1.0f + tileZ * 2.0f);
            f32(entry + 8, mixedLod && tile == 1 ? 1.0f : 2.0f);
            f32(entry + 0x10, 1.0f);
            u32(entry + 0x20, 0x10);
            const std::string name = mixedLod && tile == 0
                ? "5300000000" : "540000000" + std::to_string(tile);
            std::copy(name.begin(), name.end(), tscb.begin() + entry + 0x30);
            std::ofstream heightmap((mixedLod ? root : directory) / (name + ".hght"), std::ios::binary);
            for (int z = 0; z < 256; ++z) {
                for (int x = 0; x < 256; ++x) {
                    int value = 8000 + (tileX * 255 + x) * 3 +
                        (tileZ * 255 + z) * 5 + tileX * 40000;
                    if (mixedLod) {
                        value = tile == 0 ? 10000 : 20000;
                    } else if (tile == 0 && x == 100 && z == 100) {
                        value = 65000; // An isolated, unsupported peak.
                    }
                    const std::array<char, 2> bytes = {
                        static_cast<char>(value & 255), static_cast<char>(value >> 8)
                    };
                    heightmap.write(bytes.data(), bytes.size());
                }
            }
        }
        std::ofstream scene(root / "MainField.tscb", std::ios::binary);
        scene.write(tscb.data(), static_cast<std::streamsize>(tscb.size()));
    }
};

void checkFixture(bool missingCorner) {
    Fixture fixture;
    fixture.create(missingCorner);
    const auto scene = VulkCore::TerrainScene::load(fixture.root / "MainField.tscb", fixture.root);
    require(scene->tileCount() == (missingCorner ? 3u : 4u), "fixture tiles were not loaded");
    std::map<std::pair<int, int>, const VulkCore::TerrainTile*> tiles;
    for (const auto& chunk : scene->chunks()) {
        for (const auto& tile : chunk.tiles()) {
            tiles[{static_cast<int>(tile.metadata().gridPosition.x),
                static_cast<int>(tile.metadata().gridPosition.y)}] = &tile;
        }
    }
    int maximumJump = 0;
    for (const auto& [coordinate, tile] : tiles) {
        const auto& heights = tile->heights();
        for (std::size_t z = 0; z < 256; ++z) {
            for (std::size_t x = 0; x < 256; ++x) {
                const int value = heights[z * 256 + x];
                if (x < 255) {
                    maximumJump = std::max(maximumJump, std::abs(value - heights[z * 256 + x + 1]));
                }
                if (z < 255) {
                    maximumJump = std::max(maximumJump, std::abs(value - heights[(z + 1) * 256 + x]));
                }
            }
        }
        const auto right = tiles.find({coordinate.first + 2, coordinate.second});
        const auto below = tiles.find({coordinate.first, coordinate.second + 2});
        for (std::size_t sample = 0; sample < 256; ++sample) {
            if (right != tiles.end()) {
                require(heights[sample * 256 + 255] == right->second->heights()[sample * 256],
                    "horizontal tile edge has a height discontinuity");
            }
            if (below != tiles.end()) {
                require(heights[255 * 256 + sample] == below->second->heights()[sample],
                    "vertical tile edge has a height discontinuity");
            }
        }
    }
    std::cout << "Maximum cliff sample difference (" << scene->tileCount()
        << " tiles): " << maximumJump << '\n';
    // The step is 40000 samples. Even an incomplete corner must reduce the
    // largest adjacent difference by at least 70%, without lowering plateaus.
    require(maximumJump < 12000, "the continuous cliff was not smoothed across tiles");
    const auto& first = *tiles.at({1, 1});
    require(std::abs(static_cast<int>(first.heights()[100 * 256 + 100]) - 8800) <= 2,
        "isolated peak was not repaired");
    require(first.heights()[64 * 256 + 64] == 8512, "smoothing changed a supported planar slope");
    require(tiles.at({3, 1})->heights()[64 * 256 + 64] == 49277,
        "smoothing changed the distant plateau");

    const auto mesh = scene->buildMesh();
    constexpr std::size_t rowSize = 129;
    require(mesh.vertices.size() == scene->tileCount() * rowSize * rowSize,
        "smoothing unexpectedly changed mesh density");
    for (const auto& vertex : mesh.vertices) {
        // The fixture spans 1250 world units on each axis. Interior seams
        // must keep their global UV (e.g. U=0.5), regardless of chunk or tile.
        const glm::vec2 macroUv(vertex.terrainMapping.z, vertex.terrainMapping.w);
        const glm::vec2 expectedUv = glm::vec2(vertex.position.x, vertex.position.z) / 1250.0f;
        require(glm::distance(macroUv, expectedUv) < 0.00001f,
            "macro UV restarted at a tile boundary");
        require(std::isfinite(vertex.normal.x) && std::isfinite(vertex.normal.y) &&
            std::isfinite(vertex.normal.z) && std::abs(glm::length(vertex.normal) - 1.0f) < 0.0001f,
            "mesh contains an invalid normal");
        const auto height = scene->renderedHeightAtWorld({vertex.position.x, vertex.position.z});
        require(height.has_value() && std::abs(*height - vertex.position.y) < 0.002f,
            "rendered height query disagrees with mesh geometry");
    }
    // An interior normal must come from source gradients, independent of the
    // stride-two triangle diagonals, including along the rounded cliff edge.
    std::vector<VulkCore::Vertex> tileVertices;
    std::vector<std::uint32_t> tileIndices;
    first.appendMesh(2, scene->header().worldScale, scene->header().maximumHeight,
        tileVertices, tileIndices);
    const std::size_t probe = 64 * rowSize + 126;
    const auto samePosition = std::find_if(mesh.vertices.begin(), mesh.vertices.end(), [&](const auto& vertex) {
        return glm::distance(vertex.position, tileVertices[probe].position) < 0.0001f;
    });
    require(samePosition != mesh.vertices.end() &&
        glm::dot(samePosition->normal, tileVertices[probe].normal) > 0.99999f,
        "stitching replaced heightfield normals with triangle normals");
    std::cout << "PASS: " << scene->tileCount() << " tiles, continuous edges and corners, "
        << "peak repair, cliff smoothing, preserved slopes, consistent mesh heights/normals\n";
}

void checkStitchedChunkBounds() {
    Fixture fixture;
    fixture.create(false, true);
    const auto scene = VulkCore::TerrainScene::load(fixture.root / "MainField.tscb", fixture.root);
    const auto mesh = scene->buildMesh();
    require(mesh.chunks.size() == 2, "mixed LOD fixture must produce two chunks");
    require(mesh.chunks.front().boundsMaximum.y > scene->chunks().front().boundsMaximum().y,
        "stitched overlap must raise the coarse chunk's upper bound");
    for (const auto& chunk : mesh.chunks) {
        for (std::size_t i = chunk.indexOffset; i < chunk.indexOffset + chunk.indexCount; ++i) {
            const glm::vec3 position = mesh.vertices[mesh.indices[i]].position;
            require(glm::all(glm::greaterThanEqual(position, chunk.boundsMinimum)) &&
                glm::all(glm::lessThanEqual(position, chunk.boundsMaximum)),
                "chunk bounds omit a stitched mesh vertex");
        }
    }
}

void checkArchiveMaterialLayers() {
    const auto archivePath = std::filesystem::path(__FILE__).parent_path().parent_path() /
        "assets/terrain/source/Terrain.Tex.sbfres";
    const VulkCore::SbfresTextureArchive archive(archivePath);
    const auto entries = archive.entries();
    constexpr std::array<std::uint32_t, 88> expected{
         0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15,
        16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 17, 18,  0,
        29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44,
        45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59,  7,
        60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71,  0, 72, 73, 74,
        75, 76, 77, 78, 79, 80, 81, 82,
    };
    for (const std::string_view name : {"MaterialAlb", "MaterialCmb"}) {
        const auto entry = std::find_if(entries.begin(), entries.end(), [name](const auto& texture) {
            return texture.name == name;
        });
        require(entry != entries.end() && entry->layers == 83, "expected 83 terrain texture layers");
        const auto index = static_cast<std::size_t>(entry - entries.begin());
        const auto layers = archive.readMaterialLayerIndices(index);
        require(std::ranges::equal(layers, expected), "terrain archive material IDs must use array_index");
        const auto files = archive.readMaterialFileNames(index);
        require(files.size() == layers.size() && files[0] == "Plant_GreenGrassField_A" &&
            files[17] == "Rock_LargeCliff_A" && files[17] == files[29] &&
            files[87] == "Rock_RockBeachCoral_A",
            "terrain archive rock classification must follow file metadata in material ID order");
        using VulkCore::CliffMaterial;
        using VulkCore::cliffMaterial;
        require(cliffMaterial(files[34]) == CliffMaterial::Volcanic &&
            cliffMaterial(files[35]) == CliffMaterial::Volcanic &&
            cliffMaterial(files[8]) == CliffMaterial::Snow &&
            cliffMaterial(files[49]) == CliffMaterial::Snow &&
            cliffMaterial(files[53]) == CliffMaterial::Snow &&
            cliffMaterial(files[19]) == CliffMaterial::RedRock &&
            cliffMaterial(files[70]) == CliffMaterial::RedRock &&
            cliffMaterial(files[68]) == CliffMaterial::Stone &&
            cliffMaterial(files[16]) == CliffMaterial::Meadow &&
            cliffMaterial(files[17]) == CliffMaterial::Meadow &&
            cliffMaterial(files[84]) == CliffMaterial::Meadow,
            "regional cliffs must keep their mapped textures without replacing meadow ledges");
    }
}

void checkMaterialMaps() {
    using namespace VulkCore;
    Fixture fixture;
    fixture.create(false);
    const auto root = fixture.root / "terrain";
    const auto group = root / "5400000000.mate";
    std::filesystem::create_directories(group);
    const auto writeMap = [](const std::filesystem::path& path, const std::array<unsigned char, 4>& values) {
        std::ofstream file(path, std::ios::binary);
        for (std::size_t i = 0; i < kTerrainMaterialResolution * kTerrainMaterialResolution; ++i) {
            file.write(reinterpret_cast<const char*>(values.data()), values.size());
        }
    };
    writeMap(group / "5400000000.mate", {73, 3, 64, 17});
    writeMap(root / "5400000001.mate", {12, 3, 0, 0});
    {
        std::ofstream malformed(root / "5400000002.mate", std::ios::binary);
        malformed.put('\0');
    }
    const auto scene = TerrainScene::load(fixture.root / "MainField.tscb", fixture.root);
    require(scene->tileCount() == 4 && scene->materialTileCount() == 2,
        "height tiles must load independently of missing and malformed material grids");

    std::array<glm::vec3, 256> habitats{};
    habitats[73] = {1, 0, 0};
    habitats[3] = {0, 0, 1};
    const auto blend = scene->materialWeightsAtWorld({96.0f, 96.0f}, habitats);
    require(blend && glm::distance(*blend, glm::vec3(64.0f / 255.0f, 0.0f, 191.0f / 255.0f)) < 0.00001f &&
        !scene->materialWeightsAtWorld({96.0f, 800.0f}, habitats),
        "scattering must distinguish blended material IDs from missing material maps");

    std::array<int, 256> albedos;
    albedos.fill(-1);
    albedos[3] = 0;
    const auto incomplete = scene->buildMaterialLayers(albedos);
    require(incomplete.count == 1 && incomplete.layerForTile == std::vector<int>{-1, 0} &&
        incomplete.missingIds == std::vector<std::uint8_t>{73},
        "missing active IDs must hide their tiles, while zero-weight IDs have no effect");
    albedos[73] = 1;
    const auto complete = scene->buildMaterialLayers(albedos);
    constexpr std::size_t padded = kTerrainMaterialPaddedResolution;
    const auto sample = [&](std::size_t layer, std::size_t x, std::size_t z) {
        return complete.pixels.begin() + (layer * padded * padded + z * padded + x) * 4;
    };
    const std::array<std::uint8_t, 4> firstSample{1, 0, 64, 17};
    const std::array<std::uint8_t, 4> secondSample{0, 0, 0, 0};
    require(complete.count == 2 && complete.missingIds.empty() &&
        std::equal(firstSample.begin(), firstSample.end(), sample(0, 1, 1)),
        "material data must preserve arbitrary IDs, blend weights and the unknown channel");
    require(std::equal(secondSample.begin(), secondSample.end(), sample(0, padded - 1, padded / 2)) &&
        std::equal(firstSample.begin(), firstSample.end(), sample(1, 0, padded / 2)),
        "both sides of a shared edge must include the neighboring sample");
    require(std::equal(firstSample.begin(), firstSample.end(), sample(0, 0, padded / 2)),
        "an outer edge must clamp to its nearest sample");

    auto upload = complete.pixels;
    std::array<CliffMaterial, 256> cliffs{};
    cliffs[0] = CliffMaterial::Snow;
    cliffs[1] = CliffMaterial::Volcanic;
    encodeCliffMaterials(upload, cliffs);
    const auto shared = sample(1, 0, padded / 2) - complete.pixels.begin();
    require(upload[shared] == 1 && upload[shared + 1] == 0 && upload[shared + 2] == 64 &&
        upload[shared + 3] == (3 | (2 << 4)) && complete.pixels[shared + 3] == 17,
        "cliff metadata must follow compact layers through gutters without changing IDs or weights");

    std::array<glm::vec4, 256> palette;
    palette.fill(glm::vec4(0.0f));
    palette[0] = {0.0f, 0.0f, 1.0f, 0.0f};
    palette[1] = {1.0f, 0.0f, 0.0f, 1.0f};
    const auto macro = scene->bakeMacroAlbedo(complete, palette);
    const auto macroPixel = [&](std::uint32_t x, std::uint32_t z) {
        return macro.pixels.data() + (static_cast<std::size_t>(z) * macro.width + x) * 4;
    };
    require(macro.width == 313 && macro.height == 313, "macro map must cover the entire world extent");
    const auto* boundary = macroPixel(macro.width / 2, macro.height / 4);
    require(boundary[0] == 32 && boundary[2] == 223 && boundary[3] == 255,
        "global macro albedo must filter neighboring tiles in linear color");
    const auto* gap = macroPixel(macro.width / 4, 3 * macro.height / 4);
    require(gap[3] == 0, "missing tiles must have zero macro coverage");
    require(macro.rockCoverage.size() == macro.pixels.size(),
        "rock coverage must use the same grid as macro albedo");
    const auto edgeOffset = boundary - macro.pixels.data();
    const auto gapOffset = gap - macro.pixels.data();
    const auto plainOffset = macroPixel(3 * macro.width / 4, macro.height / 4) - macro.pixels.data();
    require(macro.rockCoverage[edgeOffset] == 32 && macro.rockCoverage[edgeOffset + 3] == 255 &&
        macro.rockCoverage[plainOffset] == 0 && macro.rockCoverage[plainOffset + 3] == 255 &&
        macro.rockCoverage[gapOffset] == 0 && macro.rockCoverage[gapOffset + 3] == 0,
        "rock coverage must filter material weights across tiles and retain distinct hole coverage");

    auto mesh = scene->buildMesh({8});
    const auto heightIndexCount = mesh.indices.size();
    mesh.selectMaterialTiles(incomplete.layerForTile);
    require(mesh.indices.size() * 4 == heightIndexCount && !mesh.chunks.empty(),
        "only the complete material tile may be submitted for rendering");
    require(std::all_of(mesh.indices.begin(), mesh.indices.end(), [&](std::uint32_t index) {
        return mesh.vertices[index].terrainMapping.x == 0.0f && mesh.vertices[index].position.x >= 625.0f;
    }), "filtered triangles must keep their remapped material layer");
}

void checkRoadMesh() {
    using namespace VulkCore;
    Fixture fixture;
    fixture.create(false);
    const auto scene = TerrainScene::load(fixture.root / "MainField.tscb", fixture.root);
    const auto mesh = scene->buildRoadMesh({TerrainRoadPath{4.0f, {{90, 96}, {105, 96}, {116, 105}}}});
    require(!mesh.indices.empty() && mesh.indices.size() % 3 == 0, "road must generate an indexed surface");
    require(scene->roadContains({100, 96}) && !scene->roadContains({100, 99}) &&
        !scene->roadContains({87, 96}), "road footprint must respect its width and endpoints");
    for (const auto& vertex : mesh.vertices) {
        const auto y = scene->renderedHeightAtWorld({vertex.position.x, vertex.position.z});
        require(y && vertex.position.y > *y && vertex.position.y < *y + 0.2f,
            "road must follow the rendered terrain");
    }
    for (std::size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto a = mesh.vertices.at(mesh.indices[i]).position;
        const auto b = mesh.vertices.at(mesh.indices[i + 1]).position;
        const auto c = mesh.vertices.at(mesh.indices[i + 2]).position;
        require(glm::cross(b - a, c - a).y > 0.0f, "road triangles must face up");
    }
    require(scene->buildRoadMesh({}).vertices.empty() && !scene->roadContains({100, 96}),
        "empty road data must clear the footprint");
}

void checkRoadLayout() {
    using namespace VulkCore;
    Fixture fixture;
    fixture.create(false);
    const auto layout = fixture.root / "layout";
    std::filesystem::create_directories(layout / "east");
    std::ofstream(layout / "west.yml") << R"(Objs:
- {HashId: !u 0x123, UnitConfigName: Tree}
Rails:
- UnitConfigName: Route
  RailPoints: [{Translate: [90, 0, 115]}, {Translate: [110, 0, 115]}]
- UnitConfigName: NavigationMeshRoad
  Width: 4
  RailPoints:
  - Translate: [90, 900, 96]
  - Translate: [110, -20, 96]
)";
    std::ofstream(layout / "east/path.yaml") << R"(Rails:
  - UnitConfigName: NavigationMeshRoad
    RailType: Bezier
    RailPoints:
      - Translate: [120, 10, 114]
        ControlPoints: [[0, 0, 0], [6, 0, 12]]
      - Translate: [144, 20, 114]
        ControlPoints: [[-6, 0, 12], [0, 0, 0]]
  - UnitConfigName: NavigationMeshRoad
    RailType: Linear
    IsClosed: true
    RailPoints:
      - Translate: [160, 0, 100]
      - Translate: [180, 0, 100]
      - Translate: [180, 0, 120]
      - Translate: [160, 0, 120]
)";
    auto paths = loadTerrainRoadLayout(layout);
    require(paths.size() == 3 && paths[2].points.size() == 2 && paths[2].width == 4.0f,
        "only road rails should be loaded, in stable tile order");
    require(paths[0].points.front() == glm::vec2(120, 114) &&
        paths[0].points.back() == glm::vec2(144, 114) && paths[0].width == 4.8f,
        "road endpoints should use world XZ and default width");
    require(paths[1].points.front() == paths[1].points.back(),
        "closed road must return to its start");

    const auto terrain = TerrainScene::load(fixture.root / "MainField.tscb", fixture.root);
    const auto mesh = terrain->buildRoadMesh(std::move(paths));
    require(terrain->hasRoadMesh() && !mesh.indices.empty() &&
        terrain->roadContains({100, 96}) && terrain->roadContains({132, 123}) &&
        terrain->roadContains({160, 110}) && !terrain->roadContains({100, 115}),
        "the generated footprint must follow the closed, linear and Bezier roads only");
    for (const auto& vertex : mesh.vertices) {
        const auto y = terrain->renderedHeightAtWorld({vertex.position.x, vertex.position.z});
        require(y && std::abs(vertex.position.y - *y - 0.10f) < 0.001f,
            "the road layout's Y coordinate must not replace terrain elevation");
    }

    const auto invalid = layout / "broken.yml";
    std::ofstream(invalid) << "Rails: [{UnitConfigName: NavigationMeshRoad, Width: bogus}]";
    bool rejected = false;
    try {
        loadTerrainRoadLayout(invalid);
    } catch (const std::exception& error) {
        rejected = std::string_view(error.what()).find("broken.yml") != std::string_view::npos;
    }
    require(rejected, "an invalid road layout must report the source file");
}

void checkGameTrails() {
    using namespace VulkCore;
    const std::filesystem::path assets(VULKCORE_TERRAIN_TEST_ASSETS);
    const auto root = assets / "terrain";
    auto terrain = TerrainScene::load(root / "MainField.tscb", root, root / "terrain_water");
    terrain->setRoadLayout(loadTerrainRoadLayout(assets / "road_layouts/game.yml"));
    require(terrain->hasRoadLayout() && !terrain->hasRoadMesh() && terrain->buildRoadGpuIndex().at(0) > 0,
        "painted trails need a GPU distance index without a raised mesh");
    // Match the GPU header, grid and seven-word segment records. Every
    // segment must remain queryable up to the outer painted blend radius.
    const auto index = terrain->buildRoadGpuIndex(true);
    const auto value = [&](std::size_t i) { return std::bit_cast<float>(index.at(i)); };
    const glm::vec2 origin(value(2), value(3));
    const float cellSize = value(4);
    require(cellSize > 0 && cellSize < std::bit_cast<float>(terrain->buildRoadGpuIndex().at(4)),
        "painted trails must use a finer candidate grid");
    const auto firstSegment = 5 + 2 * index[0] * index[1];
    require(firstSegment < index.at(5), "expected painted trail segments");
    for (auto offset = firstSegment; offset < index[5]; offset += 7) {
        const glm::vec2 a(value(offset), value(offset + 1)), b(value(offset + 2), value(offset + 3));
        const float reach = value(offset + 4) * 1.28f + 1.35f;
        for (const auto point : {a, (a + b) * 0.5f, b}) {
            for (const auto delta : {glm::vec2(reach, 0), glm::vec2(-reach, 0),
                    glm::vec2(0, reach), glm::vec2(0, -reach)}) {
                const glm::vec2 cell = glm::floor((point + delta - origin) / cellSize);
                require(cell.x >= 0 && cell.y >= 0 && cell.x < index[0] && cell.y < index[1],
                    "trail blend outside grid");
                const auto header = 5 + 2 * (std::size_t(cell.y) * index[0] + std::size_t(cell.x));
                const auto begin = index.begin() + index.at(header);
                const auto end = begin + index.at(header + 1);
                require(std::find(begin, end, offset) != end, "missing painted trail segment at blend edge");
            }
        }
    }
    require(terrain->roadContains({-180, 420}), "the game spawn must be on the meadow trail");
    std::map<std::pair<float, float>, int> junctions;
    for (const auto& path : terrain->roadPaths()) {
        for (const auto& p : path.points) {
            const auto height = terrain->renderedHeightAtWorld(p);
            const auto water = terrain->waterHeightAtWorld(p);
            require(height && (!water || *water < *height), "trail centreline outside dry terrain");
            ++junctions[{p.x, p.y}];
        }
    }
    require(std::ranges::count_if(junctions, [](const auto& entry) { return entry.second > 1; }) >= 3,
        "trails must meet at shared junctions");
    terrain->setRoadLayout({});
    require(!terrain->hasRoadLayout() && !terrain->roadContains({-180, 420}) &&
        terrain->buildRoadGpuIndex().at(0) == 0, "clearing trails must invalidate CPU and GPU coverage");
}

void checkFieldDetails(VulkCore::TerrainScene& terrain) {
    using namespace VulkCore;
    MeadowDetails field;
    const glm::vec2 spawn(96, 96);
    auto mesh = field.load(Meadow::readSettings(VULKCORE_MEADOW_TEST_RECIPE), spawn);
    const TerrainDetailTree tree{{98, terrain.renderedHeightAtWorld({98, 96}).value(), 96}, 3, 6, {0.8f,0.4f,0.1f}};
    field.setTrees({&tree, 1});
    require(field.update(terrain, spawn) && !field.update(terrain, spawn + glm::vec2(0.1f)),
        "field must cache the current camera anchor");
    std::size_t shrubs = 0, rocks = 0, flowers = 0, petals = 0;
    std::array<bool, 5> species{};
    std::size_t flock = 0, pollen = 0, drift = 0, leaves = 0;
    std::vector<const Vertex*> wings, trails;
    std::vector<bool> near(field.instances().size()), far(near.size());
    for (const auto& batch : field.ranges()) {
        const auto& part = mesh.parts.at(batch.part);
        const auto& shader = mesh.materials.at(part.materialIndex).shaderConfiguration.shader(ShaderStage::Vertex);
        if (!batch.streamed.count) {
            const glm::vec2 root(batch.transform[3].x, batch.transform[3].z);
            require(!terrain.roadContains(root), "shrub on a road");
            if (shader == "field_foliage.vert") {
                require(part.instances.count && part.instances.first + part.instances.count <= mesh.vertices.size(),
                    "invalid shrub sprays");
                ++shrubs;
            }
            continue;
        }
        for (std::uint32_t i = 0; i < batch.streamed.count; ++i) {
            const auto index = batch.streamed.first + i;
            const auto& record = field.instances().at(index);
            if (shader == "field_rock.vert") {
                glm::mat4 pose;
                std::memcpy(&pose, &record, sizeof(pose));
                require(!terrain.roadContains({pose[3].x,pose[3].z}) && record.boneWeights.x > 0, "rock placement");
                ++rocks;
            } else if (shader == "field_flowers.vert") {
                near[index] = true;
                ++petals;
            } else if (shader == "field_wings.vert" || shader == "field_glints.vert") {
                (shader == "field_wings.vert" ? wings : trails).push_back(&record);
                require(!part.castsShadow, "butterfly should not cast scenery shadows");
            } else if (shader == "field_birds.vert") {
                require(!part.castsShadow && batch.streamed.count == 7 &&
                    record.color == field.instances().at(batch.streamed.first).color &&
                    record.color.y > batch.bounds.minimum.y, "broken bird formation");
                ++flock;
            } else if (shader == "field_drift.vert") {
                require(!part.castsShadow && !mesh.materials.at(part.materialIndex).depthWrite,
                    "drifting sprites must not occlude the scene");
                if (record.color.w > 0) {
                    require(record.color == glm::vec4(tree.root, tree.radius) && record.texCoord.x == tree.crownHeight &&
                        glm::vec3(record.boneWeights) == tree.leafTint && record.normal.y < 1.5f, "falling leaf detached from tree");
                    ++leaves;
                } else {
                    ++drift;
                    if (record.normal.y > 3.5f) ++pollen;
                }
            } else {
                const glm::vec2 root(record.position);
                require(shader == "field_discs.vert" && !terrain.roadContains(root) &&
                    terrain.renderedHeightAtWorld(root) == record.color.x, "flower must use the rendered surface");
                species.at(static_cast<std::size_t>(record.normal.x)) = true;
                far[index] = true;
                ++flowers;
            }
        }
    }
    require(shrubs > 50 && rocks > 40 && flowers > 1000 && petals > 100 && petals < flowers &&
        std::all_of(species.begin(), species.end(), [](bool present) { return present; }),
        "missing field vegetation, stone groups or flower species");
    for (std::size_t i = 0; i < near.size(); ++i) require(!near[i] || far[i], "near and far flower roots differ");
    require(!wings.empty() && !trails.empty() && flock > 0 && drift == 130 && pollen == 84 && leaves > 0,
        "missing meadow life");
    for (const auto* wing : wings) {
        bool seated = false;
        for (std::size_t i = 0; i < far.size(); ++i) {
            if (!far[i]) continue;
            const auto& flower = field.instances()[i];
            if (std::memcmp(&wing->color, &flower, 2 * sizeof(glm::vec4)) == 0 &&
                wing->position == glm::vec3(flower.color)) {
                seated = true;
                break;
            }
        }
        require(seated, "butterfly must perch on the same streamed flower, including its ground sample");
    }
    for (const auto* trail : trails) {
        require(std::any_of(wings.begin(), wings.end(), [&](const Vertex* wing) {
            return std::memcmp(wing, trail, 4 * sizeof(glm::vec4)) == 0;
        }), "glint without a matching butterfly flight");
    }
    const auto grid = field.driftSurface();
    require(grid[0].z == 1.f / 8 && grid[10].w == terrain.renderedHeightAtWorld(glm::vec2(grid[0]) + 32.f),
        "incorrect centre of the airborne particle height grid");
    const auto records = field.instances();
    require(field.update(terrain, spawn + glm::vec2(8,0)) && field.driftSurface()[10].z == grid[10].w,
        "airborne height samples must stay fixed across anchor boundaries");
    require(field.updateColliders(terrain, spawn) && !field.colliders().empty(), "missing solid boulders");
    require(field.update(terrain, {420, 960}) && field.instances().empty() && field.ranges().empty() &&
        !field.updateColliders(terrain, spawn) && !field.colliders().empty(), "camera must not evict player colliders");
    require(field.update(terrain, spawn) && field.instances().size() == records.size() &&
        std::memcmp(field.instances().data(), records.data(), records.size() * sizeof(Vertex)) == 0,
        "streaming back to a field must restore its instance stream");
    const auto stoneCount = field.colliders().size();
    const auto stone = field.colliders().front();
    const glm::vec3 rock(stone.transform[3]);
    const auto stream = std::find_if(records.begin(), records.end(), [&](const Vertex& v) {
        return std::memcmp(&v, &stone.transform, sizeof(glm::mat4)) == 0;
    });
    require(stream != records.end() && stream->boneWeights == stone.rockFoot && stone.rockFoot.x > 0,
        "cut rocks must retain the render instance's height, gradient and soil");
    const auto profile = stone.rockSliceProfile(rock + glm::vec3(1.f,.5f,-1.f), false);
    require(std::abs(profile.x - (.5f + stream->boneWeights.y - stream->boneWeights.z)) < .0001f &&
        profile.y == stream->boneWeights.x && profile.z == stream->boneWeights.w && profile.w == 0.f &&
        stone.rockSliceProfile(rock, true).w == 1.f, "incorrect rock projection parameters");
    field.cutStone(rock);
    require(field.updateColliders(terrain, spawn) && field.colliders().size() + 1 == stoneCount &&
        field.update(terrain, spawn) && field.instances().size() + 1 == records.size(),
        "cut stone must leave both collider and visible instance streams");
    field.restoreStones();
    require(field.updateColliders(terrain, spawn) && field.colliders().size() == stoneCount &&
        field.update(terrain, spawn) && field.instances().size() == records.size() &&
        std::memcmp(field.instances().data(), records.data(), records.size() * sizeof(Vertex)) == 0,
        "reset must restore all uncut rocks without reshuffling vegetation");
}

void checkGrassCoverage() {
    using namespace VulkCore;
    Fixture fixture;
    fixture.create(false);
    const auto directory = fixture.root / "terrain_grass";
    const auto group = directory / "5400000000.grass.extm";
    std::filesystem::create_directories(group);
    const auto greenPath = group / "5400000000.grass.extm";
    const auto writeMap = [](const std::filesystem::path& path, std::array<unsigned char, 4> sample,
                             std::array<unsigned char, 4> edgeSample) {
        std::ofstream file(path, std::ios::binary);
        for (std::uint32_t z = 0; z < kTerrainGrassResolution; ++z) {
            for (std::uint32_t x = 0; x < kTerrainGrassResolution; ++x) {
                const auto& pixel = x < kTerrainGrassResolution / 2u ? sample : edgeSample;
                file.write(reinterpret_cast<const char*>(pixel.data()), pixel.size());
            }
        }
    };
    writeMap(greenPath, {128, 24, 150, 60}, {0, 255, 0, 0});
    writeMap(directory / "5400000001.grass.extm", {64, 180, 72, 16}, {1, 0, 0, 0});
    {
        std::ofstream file(fixture.root / "terrain/5400000000.mate", std::ios::binary);
        for (std::uint32_t z = 0; z < kTerrainMaterialResolution; ++z) {
            for (std::uint32_t x = 0; x < kTerrainMaterialResolution; ++x) {
                // Gravel north of Z=100, exposed rock west of X=285, with a strip of soil in between.
                const unsigned char id = z >= 41 ? 3 : (x < 117 ? 1 : 2);
                const std::array<unsigned char, 4> pixel{id, 2, 255, 0};
                file.write(reinterpret_cast<const char*>(pixel.data()), pixel.size());
            }
        }
    }

    const auto scene = TerrainScene::load(fixture.root / "MainField.tscb", fixture.root);
    require(scene->grassTileCount() == 2, "flat and grouped grass maps must both load");
    const auto green = scene->grassAtWorld({96.0f, 96.0f});
    const auto interpolation = scene->grassAtWorld({312.5f, 96.0f});
    const auto bare = scene->grassAtWorld({400.0f, 96.0f});
    const auto blended = scene->grassAtWorld({937.5f, 96.0f});
    const glm::vec3 linearGreen(0.00913406f, 0.30498731f, 0.04518620f);
    const glm::vec3 linearWarm(0.45641102f, 0.06480327f, 0.00518152f);
    require(green && std::abs(green->height - 128.0f / 255.0f) < 0.00001f &&
        glm::distance(green->color, linearGreen) < 0.00001f,
        "grass height must stay normalized and sRGB tint must decode to linear RGB");
    require(blended && glm::distance(blended->color, linearWarm * (64.0f / 65.0f)) < 0.00001f,
        "color interpolation must weight decoded linear RGB by grass height");
    require(interpolation && std::abs(interpolation->height - 64.0f / 255.0f) < 0.00001f &&
        glm::distance(interpolation->color, green->color) < 0.00001f,
        "empty map cells must fade height without tinting nearby grass");
    require(bare && bare->height == 0.0f, "zero-height map cells must remain bare");
    require(!scene->grassAtWorld({96.0f, 900.0f}), "missing and empty grass data must differ");

    const auto surface = scene->bakeGrassSurface();
    const auto surfacePixel = [&](unsigned x, unsigned z) {
        const auto offset = (static_cast<std::size_t>(z) * surface.width + x) * 4;
        const auto* pixel = surface.pixels.data() + offset;
        return std::array{pixel[0], pixel[1], pixel[2], pixel[3]};
    };
    require(surface.width == 313 && surface.height == 313 &&
        surfacePixel(24, 24) == std::array<std::uint8_t, 4>{24, 150, 60, 255} &&
        surfacePixel(225, 24) == std::array<std::uint8_t, 4>{169, 67, 14, 223} &&
        surfacePixel(100, 24)[3] == 0 && surfacePixel(24, 225)[3] == 0 &&
        surfacePixel(295, 24)[3] == 0,
        "ground cover must premultiply in linear space before sRGB encoding and omit bare or missing grass");

    GrassCoverage grass;
    require(grass.update(*scene, {96.0f, 96.0f}), "initial grass coverage must populate");
    std::size_t cardsInCell = 0;
    for (const auto& range : grass.ranges()) {
        if (range.lod != GrassLod::CrossCard) continue;
        for (std::uint32_t i = 0; i < range.instanceCount; ++i) {
            const auto& root = grass.instances()[range.firstInstance + i].rootHeight;
            if (root.x >= 128.0f && root.x < 144.0f && root.z >= 96.0f && root.z < 112.0f) ++cardsInCell;
        }
    }
    require(cardsInCell == 40 * 40, "every root in a fully covered LOD1 cell must have one billboard");
    const auto roadMesh = scene->buildRoadMesh({TerrainRoadPath{4.0f, {{90, 96}, {110, 96}}}});
    require(!roadMesh.indices.empty(), "grass fixture road must generate");
    const auto roadIndex = scene->buildRoadGpuIndex();
    scene->setRoadLayout(scene->roadPaths());
    require(scene->hasRoadLayout() && !scene->hasRoadMesh() && scene->buildRoadGpuIndex() == roadIndex,
        "painted trails must preserve the centreline index while dropping mesh geometry");
    checkFieldDetails(*scene);
    GrassCoverage grassBesideRoad;
    grassBesideRoad.update(*scene, {96.0f, 96.0f});
    std::size_t grassOnRoad = 0;
    std::size_t flowersOnRoad = 0;
    for (const auto& range : grassBesideRoad.ranges()) {
        for (std::uint32_t i = 0; i < range.instanceCount; ++i) {
            const auto& blade = grassBesideRoad.instances()[range.firstInstance + i];
            if (!scene->roadContains({blade.rootHeight.x, blade.rootHeight.z})) continue;
            if (isGrassVegetation(range.lod)) ++grassOnRoad;
            else ++flowersOnRoad;
        }
    }
    require(grassBesideRoad.instances().size() < grass.instances().size() &&
        flowersOnRoad == 0 && grassOnRoad < grassBesideRoad.instances().size() / 4,
        "road must strongly thin grass into sparse tufts and exclude flowers from its core");
    grassBesideRoad.setMeadowShading(true);
    grassBesideRoad.update(*scene, {96.0f, 96.0f});
    for (const auto& range : grassBesideRoad.ranges()) {
        if (!isGrassVegetation(range.lod)) continue;
        for (std::uint32_t i = 0; i < range.instanceCount; ++i) {
            const auto& root = grassBesideRoad.instances()[range.firstInstance + i].rootHeight;
            require(scene->roadInfoAtWorld({root.x, root.z}).edgeDistance >= -0.12f,
                "painted trail centre must stay free of grass");
        }
    }
    using Habitat = TerrainDetailHabitat;
    GrassCoverage terrainDetails;
    terrainDetails.setTerrainDetails({
        {TerrainDetailShape::Upright, 0.4f, 0.6f, Habitat::Meadow},
        {TerrainDetailShape::Stone, 0.2f, 0.2f, Habitat::Gravel},
        {TerrainDetailShape::Ground, 0.2f, 0.2f, Habitat::LeafLitter},
        {TerrainDetailShape::Ground, 0.2f, 0.2f, Habitat::Shell},
        {TerrainDetailShape::Upright, 0.3f, 0.4f, Habitat::ShorePlant}
    });
    std::array<glm::vec3, 256> detailMaterials{};
    detailMaterials[1] = {1, 0, 0};
    detailMaterials[3] = {0, 0, 1};
    terrainDetails.setDetailSurfaceMaterials(detailMaterials);
    const glm::vec2 tree(331.0f, 91.0f);
    constexpr float crownRadius = 6.0f;
    terrainDetails.setDetailTrees({{{tree.x, *scene->renderedHeightAtWorld(tree), tree.y}, crownRadius}});
    terrainDetails.update(*scene, {313.0f, 96.0f});
    std::array<bool, 3> seenDetailLayers{};
    for (const auto& range : terrainDetails.ranges()) {
        require(range.lod != GrassLod::FlowerCard && range.lod != GrassLod::YellowFlowerCard,
            "terrain details must replace both legacy flower layers");
        if (range.lod != GrassLod::TerrainDetail) continue;
        for (std::uint32_t i = 0; i < range.instanceCount; ++i) {
            const auto& instance = terrainDetails.instances()[range.firstInstance + i];
            const auto layer = static_cast<std::size_t>(instance.motion.w);
            require(layer < seenDetailLayers.size(), "shells and shore plants must stay out of inland terrain");
            const glm::vec2 point(instance.rootHeight.x, instance.rootHeight.z);
            const bool onRoad = scene->roadContains(point);
            const bool isRoadStone = onRoad && layer == 1;
            require(!onRoad || isRoadStone, "non-stone terrain detail roots must stay off the road");
            const auto material = scene->materialWeightsAtWorld(point, detailMaterials).value_or(glm::vec3(0.0f));
            const float grassHeight = scene->grassAtWorld(point).value_or(GrassSample{}).height;
            if (layer == 0) {
                require(instance.rootHeight.w <= grassHeight * kDefaultGrassHeight * 1.18f * 1.05f,
                    "meadow flowers must stay close to the local grass canopy");
                require(grassHeight >= 0.14f && material.x <= 0.55f,
                    "flowers must grow in non-rocky grass rather than on bare ground or cliffs");
            } else if (layer == 1) {
                require(isRoadStone || (grassHeight <= 0.21f && material.z >= 0.34f),
                    "stones must fall on exposed gravel or dirt roads");
            } else {
                require(glm::distance(point, tree) <= crownRadius && glm::distance(point, tree) >= 0.45f,
                    "leaf litter must follow the tree canopy and stay clear of the trunk");
            }
            seenDetailLayers[layer] = true;
        }
    }
    require(std::all_of(seenDetailLayers.begin(), seenDetailLayers.end(), [](bool seen) { return seen; }),
        "eligible grass, gravel and canopy must each receive their own terrain details");

    terrainDetails.setTerrainDetails({{TerrainDetailShape::Petal, 0.17f, 0.30f, Habitat::Meadow}});
    terrainDetails.update(*scene, {313.0f, 96.0f});
    bool sawBloom = false;
    for (const auto& range : terrainDetails.ranges()) {
        if (range.lod != GrassLod::TerrainDetail) continue;
        require(range.instanceCount % 4 == 0, "each bloom needs two petal and two stem cards");
        for (std::uint32_t i = 0; i < range.instanceCount; i += 4) {
            const auto* cards = &terrainDetails.instances()[range.firstInstance + i];
            for (int j = 0; j < 4; ++j) {
                const auto shape = j < 2 ? TerrainDetailShape::Petal : TerrainDetailShape::Stem;
                const float angle = cards[0].motion.x + (j % 2) * glm::half_pi<float>();
                require(cards[j].rootHeight == cards[0].rootHeight && cards[j].motion.z == cards[0].motion.z &&
                    cards[j].motion.y == static_cast<float>(shape) && std::abs(cards[j].motion.x - angle) < 1e-5f,
                    "petals and stems must cross at right angles and sway together");
            }
            sawBloom = true;
        }
    }
    require(sawBloom, "meadow must contain crossed blooms");
    terrainDetails.setMeadowShading(true);
    terrainDetails.update(*scene, {313.0f, 96.0f});
    bool sawDisc = false;
    for (const auto& range : terrainDetails.ranges()) {
        if (range.lod != GrassLod::TerrainDetail) continue;
        require(range.instanceCount % 2 == 0, "painted flowers require one stem and one bloom");
        for (std::uint32_t i = 0; i < range.instanceCount; i += 2) {
            const auto& stem = terrainDetails.instances()[range.firstInstance + i];
            const auto& disc = terrainDetails.instances()[range.firstInstance + i + 1];
            require(stem.motion.y == static_cast<float>(TerrainDetailShape::Stem) &&
                disc.motion.y == static_cast<float>(TerrainDetailShape::MeadowBloom) &&
                stem.rootHeight == disc.rootHeight && stem.motion.z == disc.motion.z &&
                !scene->roadContains({disc.rootHeight.x, disc.rootHeight.z}),
                "painted blooms must sway with their stems and stay off the road");
            sawDisc = true;
        }
    }
    require(sawDisc, "painted meadows must contain flower discs");
    terrainDetails.setMeadowFlowers(true);
    terrainDetails.update(*scene, {313.0f, 96.0f});
    require(std::ranges::none_of(terrainDetails.ranges(), [](const auto& range) {
        return range.lod == GrassLod::TerrainDetail;
    }), "field flowers must replace the legacy bloom cards");
    terrainDetails.setMeadowFlowers(false);
    terrainDetails.setMeadowShading(false);
    terrainDetails.setCoverMask(GrassCoverMask(1, 1, {0}));
    terrainDetails.update(*scene, {313.0f, 96.0f});
    for (const auto& range : terrainDetails.ranges()) {
        if (range.lod != GrassLod::TerrainDetail) continue;
        for (std::uint32_t i = 0; i < range.instanceCount; ++i) {
            require(terrainDetails.instances()[range.firstInstance + i].motion.w != 0.0f,
                "a positive grass map alone must not plant flowers in a hole in the cover mask");
        }
    }
    scene->buildRoadMesh({});
    const auto nearest = [&](glm::vec2 position, GrassLod lod) -> const GrassInstance* {
        const GrassInstance* bestInstance = nullptr;
        float distance = std::numeric_limits<float>::max();
        for (const auto& range : grass.ranges()) {
            if (range.lod != lod) continue;
            for (std::uint32_t i = 0; i < range.instanceCount; ++i) {
                const auto& instance = grass.instances()[range.firstInstance + i];
                const float next = glm::distance(
                    glm::vec2(instance.rootHeight.x, instance.rootHeight.z), position
                );
                if (next < distance) {
                    distance = next;
                    bestInstance = &instance;
                }
            }
        }
        return bestInstance;
    };
    const auto* near = nearest({102.0f, 94.0f}, GrassLod::NearMesh);
    require(near && near->rootHeight.w > 0.0f &&
        near->mapColor == std::array<std::uint16_t, 4>{599, 19987, 2961, 65535},
        "mesh blades must carry both map height and linear RGB");
    const auto* mappedCard = nearest({132.0f, 96.0f}, GrassLod::CrossCard);
    require(mappedCard && mappedCard->mapColor == near->mapColor,
        "a billboard must carry the same map RGB as nearby mesh blades");
    const auto startingRoot = near->rootHeight;
    const auto* flower = nearest({96.0f, 96.0f}, GrassLod::YellowFlowerCard);
    require(flower && flower->normalWidth.w > 0.0f && flower->normalWidth.w <= 0.092f,
        "vegetated grass maps must support small yellow flowers");
    const auto* wildflower = nearest({96.0f, 96.0f}, GrassLod::FlowerCard);
    require(wildflower && wildflower->rootHeight.w > 0.0f,
        "both flower layers must be able to grow on vegetated grass maps");
    require(flower + 1 < grass.instances().data() + grass.instances().size(),
        "each flower must have a second card");
    const auto& otherCard = *(flower + 1);
    require(otherCard.rootHeight == flower->rootHeight &&
        std::abs(otherCard.motion.x - flower->motion.x - glm::half_pi<float>()) < 0.00001f &&
        otherCard.motion.z == flower->motion.z,
        "the two flower cards must share their root and wind phase");
    constexpr auto tuft = terrainGrassTemplate(GrassLod::CrossCard, true);
    static_assert(tuft.firstIndex == kMeadowFarTuft.firstIndex && tuft.indexCount == 18);
    static_assert(terrainGrassTemplate(GrassLod::CrossCard, false).indexCount == 6);
    static_assert(terrainGrassTemplate(GrassLod::TerrainDetail, true).indexCount == 6);
    const auto paintedNear = grassFadeDistances(GrassLod::NearMesh, true);
    const auto paintedFar = grassFadeDistances(GrassLod::CrossCard, true);
    require(paintedNear.z == paintedFar.x && paintedNear.w == paintedFar.y && paintedFar.z > paintedFar.y,
        "painted meadow must cover the entire mesh to tuft transition");
    const auto nearFade = grassFadeDistances(GrassLod::NearMesh);
    const auto crossFade = grassFadeDistances(GrassLod::CrossCard);
    require(nearFade.z == 30.0f && nearFade.w == 40.0f &&
        crossFade.x == nearFade.z && crossFade.y == nearFade.w && crossFade.z > crossFade.y,
        "the grass cross cards must cover the mesh fade range");
    require(grassLodForLayer(1) == GrassLod::CrossCard && !grassLodForLayer(2) &&
        grassLodForLayer(3) == GrassLod::FlowerCard && grassLodForLayer(4) == GrassLod::YellowFlowerCard,
        "legacy and yellow flowers must use distinct, stable node IDs");
    const auto* expandedNear = nearest({124.0f, 96.0f}, GrassLod::NearMesh);
    require(expandedNear && std::abs(expandedNear->rootHeight.x - 124.0f) < 1.0f,
        "mesh blades must populate the start of the card handoff");
    require(!grass.update(*scene, {97.0f, 97.0f}), "movement within an anchor must retain buffers");
    require(grass.update(*scene, {107.0f, 96.0f}) &&
        nearest({102.0f, 94.0f}, GrassLod::NearMesh)->rootHeight == startingRoot,
        "retained grass roots must not jump when the coverage shifts");
    require(grass.update(*scene, {435.0f, 96.0f}) &&
        nearest({435.0f, 96.0f}, GrassLod::NearMesh) == nullptr &&
        nearest({435.0f, 96.0f}, GrassLod::FlowerCard) == nullptr &&
        nearest({435.0f, 96.0f}, GrassLod::YellowFlowerCard) == nullptr,
        "moving onto mapped bare ground must not generate local grass or flowers");
    const auto* distantCard = nearest({435.0f, 96.0f}, GrassLod::CrossCard);
    require(!distantCard || std::abs(distantCard->rootHeight.x - 435.0f) > 60.0f,
        "LOD1 roots must stay outside the bare patch even when its neighbors are in range");
    require(grass.update(*scene, {900.0f, 96.0f}), "long movement must update grass coverage");
    near = nearest({900.0f, 96.0f}, GrassLod::NearMesh);
    require(near && near->rootHeight.w < startingRoot.w &&
        std::abs(near->rootHeight.x - 900.0f) < 2.0f &&
        near->mapColor == std::array<std::uint16_t, 4>{29911, 4247, 340, 65535},
        "grass coverage must follow long movement and adopt the new map");
    require(grass.update(*scene, {1180.0f, 96.0f}), "the short grass area must update coverage");
    const auto* shortGrass = nearest({1180.0f, 96.0f}, GrassLod::NearMesh);
    require(shortGrass && shortGrass->mapColor == std::array<std::uint16_t, 4>{0, 0, 0, 65535} &&
        shortGrass->rootHeight.w > 0.0f && shortGrass->rootHeight.w < 0.01f,
        "near grass must retain black RGB and the smallest positive grass map height");
    const auto& root = shortGrass->rootHeight;
    const auto ground = scene->renderedHeightAtWorld({root.x, root.z});
    require(ground && root.y >= *ground && root.y - *ground < root.w * 0.1f,
        "tiny blades must sit on the rendered ground");
    require(!nearest({1180.0f, 96.0f}, GrassLod::CrossCard),
        "tufts too small to cover the LOD1 grid must not populate the card buffer");

    require(grass.update(*scene, {96.0f, 900.0f}) && grass.instances().empty() && grass.ranges().empty(),
        "terrain without a grass map must not spawn fallback grass or flowers");

    const GrassCoverMask cover(4, 2, {127, 255, 255, 127, 127, 255, 255, 127});
    require(cover.contains({6.0f, 6.0f}) && cover.contains({-6.0f, -6.0f}),
        "a bright block center must survive all rotations, including in negative coordinates");
    int coveredCount = 0;
    int xNeighborDifferences = 0;
    int zNeighborDifferences = 0;
    for (int z = 0; z < 24; ++z) {
        for (int x = 0; x < 24; ++x) {
            const glm::vec2 point = (glm::vec2(x, z) + 0.5f) * 0.5f;
            const bool covered = cover.contains(point);
            coveredCount += covered;
            xNeighborDifferences += covered != cover.contains(point + glm::vec2(GrassCoverMask::kTileSize, 0.0f));
            zNeighborDifferences += covered != cover.contains(point - glm::vec2(0.0f, GrassCoverMask::kTileSize));
        }
    }
    require(coveredCount > 0 && coveredCount < 24 * 24 &&
        xNeighborDifferences > 0 && zNeighborDifferences > 0,
        "neighboring blocks in both axes must vary the mask pattern");
    require(!cover.contains({11.0f, 8.0f}) && !cover.contains({6.0f, 1.0f}),
        "points covered only by the removed rotations must remain bare");
    const GrassCoverMask dark(1, 1, {127});
    require(!dark.contains({1.0f, -6.0f}), "a below-threshold sample must stay uncovered");
    grass.setCoverMask(cover);
    require(grass.update(*scene, {96.0f, 620.0f}), "replacing the cover must rebuild cached grass roots");
    std::array<std::size_t, 2> coverageCounts{};
    for (const auto& range : grass.ranges()) {
        for (std::uint32_t i = 0; i < range.instanceCount; ++i) {
            const auto& root = grass.instances()[range.firstInstance + i].rootHeight;
            const auto map = scene->grassAtWorld({root.x, root.z});
            require(map && map->height > 0.0f, "no instance may cross onto unmapped or bare ground");
            if (!isGrassVegetation(range.lod)) continue;
            if (range.lod == GrassLod::NearMesh) {
                require(cover.contains({root.x, root.z}), "near grass must use the block's rotated mask at every root");
            }
            ++coverageCounts[range.lod == GrassLod::NearMesh ? 0 : 1];
        }
    }
    require(coverageCounts[0] > 0 && coverageCounts[1] > 0, "the paths must contain mesh blades and grass billboards");
    grass.setCoverMask(dark);
    require(grass.update(*scene, {96.0f, 620.0f}) &&
        std::ranges::none_of(grass.ranges(), [](const auto& range) { return range.lod == GrassLod::NearMesh; }) &&
        std::ranges::any_of(grass.ranges(), [](const auto& range) { return range.lod == GrassLod::CrossCard; }),
        "the fine rotated mask must not punch holes in the card canopy");
    grass.setCoverMask(cover);
    grass.update(*scene, {96.0f, 620.0f});
    const auto* cross = nearest({126.0f, 604.0f}, GrassLod::CrossCard);
    require(cross != nullptr, "the rotated cover must allow some grass billboards");
    const auto stableCardRoot = cross->rootHeight;
    const glm::vec2 bladeProbe(96.0f, 620.0f);
    const auto* blade = nearest(bladeProbe, GrassLod::NearMesh);
    require(blade != nullptr, "the rotated cover must accept some near blades");
    const auto stableBladeRoot = blade->rootHeight;
    require(grass.update(*scene, {96.0f, 900.0f}) && grass.instances().empty() &&
        grass.update(*scene, {96.0f, 620.0f}), "leaving the mask blocks must evict and rebuild them");
    cross = nearest({126.0f, 604.0f}, GrassLod::CrossCard);
    blade = nearest(bladeProbe, GrassLod::NearMesh);
    require(cross && cross->rootHeight == stableCardRoot && blade && blade->rootHeight == stableBladeRoot,
        "rotated cover must make the same placement decisions after caches are rebuilt");

    require(!nearest(bladeProbe, GrassLod::DistantWoods), "legacy terrain must not allocate distant woods");
    grass.setMeadowShading(true);
    require(grass.update(*scene, bladeProbe), "changing the shading mode must rebuild the same anchor");
    const auto* grove = nearest(bladeProbe, GrassLod::DistantWoods);
    require(grove && grove->rootHeight.w > 0.0f, "painted terrain must place distant woods on the grass map");
    const auto stableTree = grove->rootHeight;
    const auto stableSprite = grove->motion;
    std::array<bool, 4> treeTypes{};
    for (const auto& range : grass.ranges()) {
        if (range.lod != GrassLod::DistantWoods) continue;
        for (std::uint32_t i = 0; i < range.instanceCount; ++i) {
            const auto motion = grass.instances()[range.firstInstance + i].motion;
            require(motion.x == 0 && motion.y >= 0 && motion.y < 4 && motion.y == std::floor(motion.y),
                "decorative trees must select a valid atlas tile");
            treeTypes[static_cast<unsigned>(motion.y)] = true;
        }
    }
    require(std::count(treeTypes.begin(), treeTypes.end(), true) > 1, "a hillside needs varied tree silhouettes");
    const auto treeGrass = scene->grassAtWorld({stableTree.x, stableTree.z});
    require(treeGrass && treeGrass->height > 0.0f, "trees must stay on vegetated ground");
    grass.setMeadowShading(false);
    require(grass.update(*scene, bladeProbe) && !nearest(bladeProbe, GrassLod::DistantWoods),
        "switching back must drop the meadow decoration");
    grass.setMeadowShading(true);
    grass.update(*scene, bladeProbe);
    grove = nearest(bladeProbe, GrassLod::DistantWoods);
    require(grove && grove->rootHeight == stableTree && grove->motion == stableSprite,
        "rebuilding the same hillside must preserve its silhouettes");
    const GrassInstance planted{{bladeProbe.x, 0, bladeProbe.y, 8}, {0, 1, 0, 0}, {145, 2, 0, 0.5f}};
    grass.setTreeBillboards({planted});
    require(grass.update(*scene, bladeProbe), "planted tree changes must refresh the instance stream");
    grove = nearest(bladeProbe, GrassLod::DistantWoods);
    require(grove && grove->rootHeight == planted.rootHeight && grove->motion == planted.motion,
        "planted trees must retain their own switch distance and species");

    std::filesystem::resize_file(greenPath, 100);
    bool rejected = false;
    try {
        TerrainScene::load(fixture.root / "MainField.tscb", fixture.root);
    } catch (const std::runtime_error& error) {
        rejected = std::string(error.what()).find("grass map") != std::string::npos;
    }
    require(rejected, "a truncated grass map must fail with a clear error");
    std::cout << "PASS: grass map height/RGB, missing and bare ground, rotated cover and stable roots\n";
}

void checkFrustum() {
    using VulkCore::isOutsideVulkanFrustum;
    const glm::mat4 identity(1.0f);
    require(isOutsideVulkanFrustum(identity, {-0.2f, -0.2f, -0.8f}, {0.2f, 0.2f, -0.2f}),
        "Vulkan near clip boundary is z = 0");
    require(!isOutsideVulkanFrustum(identity, {-0.2f, -0.2f, -0.2f}, {0.2f, 0.2f, 0.2f}),
        "a chunk spanning the near plane must remain visible");
    require(!isOutsideVulkanFrustum(identity, {-2.0f, -2.0f, 0.5f}, {2.0f, 2.0f, 0.7f}),
        "a box covering the viewport is visible even with all corners outside");
    require(!isOutsideVulkanFrustum(identity, {1.0f, -0.2f, 0.1f}, {2.0f, 0.2f, 0.9f}),
        "a box touching a side plane must remain visible");

    const glm::mat4 projection = glm::perspectiveRH_ZO(glm::radians(45.0f), 16.0f / 9.0f, 0.1f, 100.0f);
    const glm::vec3 eye(0.0f);
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const glm::mat4 forward = projection * glm::lookAt(eye, {0.0f, 0.0f, -1.0f}, up);
    const glm::mat4 backward = projection * glm::lookAt(eye, {0.0f, 0.0f, 1.0f}, up);
    const glm::vec3 minimum(-1.0f, -1.0f, -1.0f);
    const glm::vec3 maximum(1.0f);
    const auto terrainAt = [&](float distance) {
        return glm::translate(identity, {0.0f, 0.0f, distance});
    };
    const glm::mat4 distantTerrain = terrainAt(-95.0f);
    require(!isOutsideVulkanFrustum(forward * distantTerrain, minimum, maximum),
        "distant terrain inside the current far plane was rejected");
    require(isOutsideVulkanFrustum(backward * distantTerrain, minimum, maximum),
        "terrain behind the new view was retained");
    require(!isOutsideVulkanFrustum(backward * terrainAt(95.0f), minimum, maximum),
        "distant terrain on the other side was rejected after turning");
    require(!isOutsideVulkanFrustum(forward * terrainAt(-100.0f), minimum, maximum),
        "a chunk spanning the far plane must remain visible");
    require(isOutsideVulkanFrustum(forward * terrainAt(-110.0f), minimum, maximum),
        "a chunk entirely outside the far plane was retained");
    auto invalid = identity;
    invalid[0][0] = std::numeric_limits<float>::quiet_NaN();
    require(!isOutsideVulkanFrustum(invalid, minimum, maximum),
        "an invalid transform must conservatively retain the chunk");
}

} // namespace

int main() {
    try {
        checkFixture(false);
        checkFixture(true);
        checkStitchedChunkBounds();
        checkMaterialMaps();
        checkArchiveMaterialLayers();
        checkGrassCoverage();
        checkRoadMesh();
        checkRoadLayout();
        checkGameTrails();
        checkFrustum();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
