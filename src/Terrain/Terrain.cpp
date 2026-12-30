#include "vulkcore/Terrain/Terrain.hpp"
#include "vulkcore/Terrain/Meadow.hpp"

#include "vulkcore/Utils/FileUtils.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <map>
#include <numbers>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace VulkCore {

namespace {

constexpr std::size_t kTscbHeaderSize = 0x34;
constexpr std::size_t kTscbMaterialRecordSize = 0x14;
constexpr float kTerrainGridSize = 32.0f;
constexpr float kTerrainWorldExtentMultiplier = 20.0f;

const auto kGrassSrgbToLinear = [] {
    std::array<float, 256> lookup{};
    for (std::size_t i = 0; i < lookup.size(); ++i) {
        const float srgb = static_cast<float>(i) / 255.0f;
        lookup[i] = srgb <= 0.04045f ? srgb / 12.92f : std::pow((srgb + 0.055f) / 1.055f, 2.4f);
    }
    return lookup;
}();

std::uint32_t readU32BE(const std::vector<char>& data, std::size_t offset) {
    if (offset > data.size() || data.size() - offset < sizeof(std::uint32_t)) {
        throw std::runtime_error("TSCB contains a truncated 32-bit value");
    }
    return (static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset])) << 24) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset + 1])) << 16) |
        (static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset + 2])) << 8) |
        static_cast<std::uint32_t>(static_cast<unsigned char>(data[offset + 3]));
}

float readF32BE(const std::vector<char>& data, std::size_t offset) {
    const std::uint32_t bits = readU32BE(data, offset);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

void requireRange(
    const std::vector<char>& data,
    std::size_t offset,
    std::size_t length,
    const char* description
) {
    if (offset > data.size() || length > data.size() - offset) {
        throw std::runtime_error(std::string("TSCB contains a truncated ") + description);
    }
}

std::filesystem::path findHeightmapPath(
    const std::filesystem::path& terrainRoot,
    const std::string& fileBase
) {
    std::vector<std::filesystem::path> candidates;
    // Extracted SARC directories are named after the first file in a group
    // of four: 540000003B.hght lives in 5400000038.hght, for example.
    if (fileBase.size() >= 2) {
        const auto hexValue = [](char value) -> int {
            if (value >= '0' && value <= '9') {
                return value - '0';
            }
            if (value >= 'A' && value <= 'F') {
                return value - 'A' + 10;
            }
            if (value >= 'a' && value <= 'f') {
                return value - 'a' + 10;
            }
            return -1;
        };
        const int high = hexValue(fileBase[fileBase.size() - 2]);
        const int low = hexValue(fileBase[fileBase.size() - 1]);
        if (high >= 0 && low >= 0) {
            const int groupedValue = ((high << 4) | low) & ~0x3;
            std::string groupBase = fileBase;
            constexpr char hexDigits[] = "0123456789ABCDEF";
            groupBase[groupBase.size() - 2] = hexDigits[groupedValue >> 4];
            groupBase[groupBase.size() - 1] = hexDigits[groupedValue & 0xF];
            candidates.push_back(
                terrainRoot / "terrain" / (groupBase + ".hght") / (fileBase + ".hght")
            );
        }
    }

    candidates.push_back(terrainRoot / "terrain" / (fileBase + ".hght") / fileBase);
    candidates.push_back(
        terrainRoot / "terrain" / (fileBase + ".hght") / (fileBase + ".hght")
    );
    candidates.push_back(terrainRoot / "terrain" / (fileBase + ".hght"));
    candidates.push_back(terrainRoot / (fileBase + ".hght"));
    for (const auto& candidate : candidates) {
        std::error_code error;
        if (std::filesystem::is_regular_file(candidate, error)) {
            return candidate;
        }
    }
    return {};
}

std::filesystem::path findSurfaceTilePath(
    const std::filesystem::path& root,
    const std::string& fileBase,
    const std::string& extension
) {
    if (root.empty()) {
        return {};
    }

    std::vector<std::filesystem::path> candidates;
    // Extracted SARC directories use the first file in each group of four.
    if (fileBase.size() >= 2) {
        const auto hexValue = [](char value) -> int {
            if (value >= '0' && value <= '9') {
                return value - '0';
            }
            if (value >= 'A' && value <= 'F') {
                return value - 'A' + 10;
            }
            if (value >= 'a' && value <= 'f') {
                return value - 'a' + 10;
            }
            return -1;
        };
        const int high = hexValue(fileBase[fileBase.size() - 2]);
        const int low = hexValue(fileBase[fileBase.size() - 1]);
        if (high >= 0 && low >= 0) {
            const int groupedValue = ((high << 4) | low) & ~0x3;
            std::string groupBase = fileBase;
            constexpr char hexDigits[] = "0123456789ABCDEF";
            groupBase[groupBase.size() - 2] = hexDigits[groupedValue >> 4];
            groupBase[groupBase.size() - 1] = hexDigits[groupedValue & 0xF];
            candidates.push_back(
                root / (groupBase + extension) /
                    (fileBase + extension)
            );
        }
    }

    candidates.push_back(
        root / (fileBase + extension) /
            (fileBase + extension)
    );
    candidates.push_back(root / (fileBase + extension));
    for (const auto& candidate : candidates) {
        std::error_code error;
        if (std::filesystem::is_regular_file(candidate, error)) {
            return candidate;
        }
    }
    return {};
}

using SurfaceCell = std::pair<int, int>;
constexpr float kSurfaceCellSize = 256.0f;

SurfaceCell surfaceCell(glm::vec2 point) {
    return {
        static_cast<int>(std::floor(point.x / kSurfaceCellSize)),
        static_cast<int>(std::floor(point.y / kSurfaceCellSize))
    };
}

std::pair<glm::vec2, glm::vec2> surfaceArea(
    const TerrainTileMetadata& metadata, float worldScale
) {
    const float scale = worldScale * kTerrainWorldExtentMultiplier / kTerrainGridSize;
    return {
        (metadata.gridPosition - metadata.areaSize * 0.5f) * scale,
        (metadata.gridPosition + metadata.areaSize * 0.5f) * scale
    };
}

void indexSurfaceTile(
    std::map<SurfaceCell, std::vector<std::size_t>>& index,
    glm::vec2 minimum, glm::vec2 maximum, std::size_t tile
) {
    const auto [minX, minZ] = surfaceCell(minimum);
    const auto [maxX, maxZ] = surfaceCell(maximum);
    for (int z = minZ; z <= maxZ; ++z) {
        for (int x = minX; x <= maxX; ++x) {
            index[{x, z}].push_back(tile);
        }
    }
}

bool containsPoint(glm::vec2 point, glm::vec2 minimum, glm::vec2 maximum) {
    return point.x >= minimum.x && point.y >= minimum.y &&
        point.x <= maximum.x && point.y <= maximum.y;
}

std::vector<std::uint16_t> loadHeightSamples(const std::filesystem::path& path) {
    const std::vector<char> bytes = readBinaryFile(path);
    constexpr std::size_t expectedBytes =
        static_cast<std::size_t>(kTerrainHeightmapResolution) *
        kTerrainHeightmapResolution * sizeof(std::uint16_t);
    if (bytes.size() != expectedBytes) {
        throw std::runtime_error(
            "heightmap must contain exactly 256x256 little-endian uint16 samples: " +
            path.string()
        );
    }

    std::vector<std::uint16_t> samples(
        static_cast<std::size_t>(kTerrainHeightmapResolution) *
        kTerrainHeightmapResolution
    );
    for (std::size_t index = 0; index < samples.size(); ++index) {
        const std::uint32_t low = static_cast<unsigned char>(bytes[index * 2]);
        const std::uint32_t high = static_cast<unsigned char>(bytes[index * 2 + 1]);
        samples[index] = static_cast<std::uint16_t>(low | (high << 8));
    }

    // A few extracted tiles contain isolated one-sample spikes. They are not
    // broad cliffs: the center sample is a strict local extremum and differs
    // substantially from all eight neighbours. Connecting such a point with
    // triangles creates a needle-like pyramid, and changing mesh stride only
    // changes how many of those pyramids are visible. Replace only these
    // unsupported extrema with the neighbourhood median; leave supported
    // ridges and genuine cliffs untouched.
    constexpr int kIsolatedSpikeThreshold = 2048; // roughly 25 m at 800 m range
    constexpr int kNeighbourSupportThreshold = kIsolatedSpikeThreshold / 4;
    std::vector<std::uint16_t> repairedSamples = samples;
    for (std::uint32_t z = 1; z + 1 < kTerrainHeightmapResolution; ++z) {
        for (std::uint32_t x = 1; x + 1 < kTerrainHeightmapResolution; ++x) {
            const std::size_t index =
                static_cast<std::size_t>(z) * kTerrainHeightmapResolution + x;
            const int center = static_cast<int>(samples[index]);
            std::array<int, 8> neighbours{};
            std::size_t neighbourIndex = 0;
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dz == 0) {
                        continue;
                    }
                    neighbours[neighbourIndex++] = static_cast<int>(samples[
                        static_cast<std::size_t>(z + dz) * kTerrainHeightmapResolution +
                        static_cast<std::size_t>(x + dx)
                    ]);
                }
            }
            std::sort(neighbours.begin(), neighbours.end());
            const int median = neighbours[neighbours.size() / 2];
            const int minimum = neighbours.front();
            const int maximum = neighbours.back();
            const int deviation = std::abs(center - median);
            const int supportingNeighbours = static_cast<int>(std::count_if(
                neighbours.begin(),
                neighbours.end(),
                [center](int neighbour) {
                    return std::abs(neighbour - center) <= kNeighbourSupportThreshold;
                }
            ));
            const bool isolatedExtremum =
                (center > maximum || center < minimum) &&
                deviation > kIsolatedSpikeThreshold &&
                supportingNeighbours == 0;
            if (isolatedExtremum) {
                repairedSamples[index] = static_cast<std::uint16_t>(median);
            }
        }
    }
    samples.swap(repairedSamples);
    return samples;
}

std::vector<WaterSample> loadWaterSamples(const std::filesystem::path& path) {
    const std::vector<char> bytes = readBinaryFile(path);
    constexpr std::size_t kBytesPerSample = 8;
    constexpr std::size_t expectedBytes =
        static_cast<std::size_t>(kTerrainWaterResolution) *
        kTerrainWaterResolution * kBytesPerSample;
    if (bytes.size() != expectedBytes) {
        throw std::runtime_error(
            "water map must contain exactly 64x64 8-byte samples: " + path.string()
        );
    }

    auto readU16LE = [&bytes](std::size_t offset) -> std::uint16_t {
        return static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[offset])) |
            (static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[offset + 1])) << 8)
        );
    };

    std::vector<WaterSample> samples;
    samples.reserve(
        static_cast<std::size_t>(kTerrainWaterResolution) *
        kTerrainWaterResolution
    );
    for (std::size_t offset = 0; offset < bytes.size(); offset += kBytesPerSample) {
        const std::uint8_t material = static_cast<std::uint8_t>(
            static_cast<unsigned char>(bytes[offset + 7])
        );
        if (material >= 8) {
            throw std::runtime_error(
                "water map contains an unsupported material index: " + path.string()
            );
        }
        samples.push_back({
            readU16LE(offset),
            readU16LE(offset + 2),
            readU16LE(offset + 4),
            material
        });
    }
    return samples;
}

std::uint32_t lodFromFileBase(const std::string& fileBase) {
    if (fileBase.size() < 2 || fileBase.front() != '5' ||
        fileBase[1] < '0' || fileBase[1] > '9') {
        return 0;
    }
    return static_cast<std::uint32_t>(fileBase[1] - '0');
}

std::string readRelativeString(
    const std::vector<char>& data,
    std::size_t entryOffset,
    std::uint32_t relativeOffset
) {
    const std::size_t stringOffset = entryOffset + 0x20u + relativeOffset;
    if (stringOffset >= data.size()) {
        throw std::runtime_error("TSCB contains an invalid terrain file name offset");
    }
    const auto end = std::find(
        data.begin() + static_cast<std::ptrdiff_t>(stringOffset),
        data.end(),
        '\0'
    );
    if (end == data.end()) {
        throw std::runtime_error("TSCB terrain file name is not null terminated");
    }
    return std::string(
        data.begin() + static_cast<std::ptrdiff_t>(stringOffset),
        end
    );
}

struct ParsedTile {
    TerrainTileMetadata metadata;
    std::vector<std::uint16_t> heights;
};

bool loadCancelled(const std::atomic<bool>* cancelled) {
    return cancelled && cancelled->load(std::memory_order_relaxed);
}

void smoothTerrainHeights(std::vector<ParsedTile>& tiles, const std::atomic<bool>* cancelled) {
    constexpr std::size_t resolution = kTerrainHeightmapResolution;
    constexpr std::size_t last = resolution - 1;
    constexpr std::size_t missing = std::numeric_limits<std::size_t>::max();
    // Eight separable binomial passes have a standard deviation of two source
    // samples (about 4.9 m for MainField). Filter sub-grid cliff teeth before
    // stride-two sampling while retaining broad mountains and plateaus.
    constexpr int kSmoothingPasses = 8;
    using TileKey = std::tuple<std::uint32_t, float, int, int>;
    using SampleReference = std::pair<std::size_t, std::size_t>;
    std::map<TileKey, std::size_t> tileLookup;
    std::map<TileKey, std::vector<SampleReference>> corners;
    std::vector<TileKey> tileKeys;
    std::vector<std::vector<float>> samples;
    tileKeys.reserve(tiles.size());
    samples.reserve(tiles.size());
    for (std::size_t index = 0; index < tiles.size(); ++index) {
        const auto& metadata = tiles[index].metadata;
        const int x = static_cast<int>(std::lround(
            metadata.gridPosition.x / metadata.areaSize - 0.5f
        ));
        const int z = static_cast<int>(std::lround(
            metadata.gridPosition.y / metadata.areaSize - 0.5f
        ));
        const TileKey key{metadata.lod, metadata.areaSize, x, z};
        tileLookup.emplace(key, index);
        tileKeys.push_back(key);
        samples.emplace_back(tiles[index].heights.begin(), tiles[index].heights.end());
        for (int dz = 0; dz <= 1; ++dz) {
            for (int dx = 0; dx <= 1; ++dx) {
                corners[{metadata.lod, metadata.areaSize, x + dx, z + dz}].push_back({
                    index, static_cast<std::size_t>(dz) * last * resolution + dx * last
                });
            }
        }
    }

    // A shared edge is sample 255 in one tile and 0 in the next. Its next
    // neighbour is sample 1, rather than the duplicated edge sample. Only
    // join tiles with the same source spacing; clamp at missing neighbours.
    std::vector<std::array<std::size_t, 4>> neighbours(tiles.size());
    for (std::size_t index = 0; index < tiles.size(); ++index) {
        const auto [lod, size, x, z] = tileKeys[index];
        const std::array<TileKey, 4> keys = {{
            {lod, size, x - 1, z}, {lod, size, x + 1, z},
            {lod, size, x, z - 1}, {lod, size, x, z + 1}
        }};
        for (std::size_t direction = 0; direction < keys.size(); ++direction) {
            const auto found = tileLookup.find(keys[direction]);
            neighbours[index][direction] = found == tileLookup.end()
                ? missing : found->second;
        }
    }

    const auto stitchSamples = [&]() {
        for (std::size_t index = 0; index < tiles.size(); ++index) {
            const auto& adjacent = neighbours[index];
            for (std::size_t coordinate = 1; coordinate < last; ++coordinate) {
                if (adjacent[1] != missing) {
                    float& left = samples[index][coordinate * resolution + last];
                    float& right = samples[adjacent[1]][coordinate * resolution];
                    left = right = (left + right) * 0.5f;
                }
                if (adjacent[3] != missing) {
                    float& top = samples[index][last * resolution + coordinate];
                    float& bottom = samples[adjacent[3]][coordinate];
                    top = bottom = (top + bottom) * 0.5f;
                }
            }
        }
        // Handle corners together, including incomplete groups of tiles.
        // Pairwise edge averages alone give order-dependent corner heights.
        for (const auto& [key, references] : corners) {
            (void)key;
            float sum = 0.0f;
            for (const auto& [tile, sample] : references) {
                sum += samples[tile][sample];
            }
            const float average = sum / static_cast<float>(references.size());
            for (const auto& [tile, sample] : references) {
                samples[tile][sample] = average;
            }
        }
    };

    stitchSamples();
    auto filtered = samples;
    for (int pass = 0; pass < kSmoothingPasses; ++pass) {
        for (int axis = 0; axis < 2; ++axis) {
            const std::size_t step = axis == 0 ? 1 : resolution;
            for (std::size_t tile = 0; tile < tiles.size(); ++tile) {
                if (loadCancelled(cancelled)) return;
                const auto& source = samples[tile];
                const std::size_t previousTile = neighbours[tile][axis * 2];
                const std::size_t nextTile = neighbours[tile][axis * 2 + 1];
                for (std::size_t z = 0; z < resolution; ++z) {
                    for (std::size_t x = 0; x < resolution; ++x) {
                        const std::size_t index = z * resolution + x;
                        const std::size_t coordinate = axis == 0 ? x : z;
                        const float previous = coordinate > 0 ? source[index - step]
                            : previousTile == missing ? source[index]
                            : samples[previousTile][index + (last - 1) * step];
                        const float next = coordinate < last ? source[index + step]
                            : nextTile == missing ? source[index]
                            : samples[nextTile][index - (last - 1) * step];
                        filtered[tile][index] =
                            (previous + source[index] * 2.0f + next) * 0.25f;
                    }
                }
            }
            samples.swap(filtered);
        }
        stitchSamples();
    }
    for (std::size_t tile = 0; tile < tiles.size(); ++tile) {
        for (std::size_t index = 0; index < samples[tile].size(); ++index) {
            tiles[tile].heights[index] = static_cast<std::uint16_t>(
                std::lround(samples[tile][index])
            );
        }
    }
}

struct TerrainVertexKey {
    std::int64_t x = 0;
    std::int64_t z = 0;

    bool operator==(const TerrainVertexKey& other) const {
        return x == other.x && z == other.z;
    }
};

struct TerrainVertexKeyHash {
    std::size_t operator()(const TerrainVertexKey& key) const {
        const std::size_t xHash = std::hash<std::int64_t>{}(key.x);
        const std::size_t zHash = std::hash<std::int64_t>{}(key.z);
        return xHash ^ (zHash + static_cast<std::size_t>(0x9e3779b9) +
            (xHash << 6) + (xHash >> 2));
    }
};

TerrainVertexKey terrainVertexKey(const Vertex& vertex) {
    constexpr double kCoordinateQuantization = 1000.0;
    return {
        static_cast<std::int64_t>(std::llround(
            static_cast<double>(vertex.position.x) * kCoordinateQuantization
        )),
        static_cast<std::int64_t>(std::llround(
            static_cast<double>(vertex.position.z) * kCoordinateQuantization
        ))
    };
}

void stitchTerrainMesh(TerrainMeshData& mesh, const std::atomic<bool>* cancelled) {
    std::unordered_map<TerrainVertexKey, std::vector<std::uint32_t>, TerrainVertexKeyHash>
        vertexGroups;
    vertexGroups.reserve(mesh.vertices.size());
    for (std::size_t index = 0; index < mesh.vertices.size(); ++index) {
        if ((index & 4095u) == 0 && loadCancelled(cancelled)) return;
        vertexGroups[terrainVertexKey(mesh.vertices[index])].push_back(
            static_cast<std::uint32_t>(index)
        );
    }

    // Keep normals derived from the full, filtered heightfield. Recomputing
    // them from decimated triangles exposes mesh diagonals in slope-based
    // material blends and lighting on distant hills.
    for (const auto& [key, indices] : vertexGroups) {
        (void)key;
        if (indices.size() < 2) {
            continue;
        }
        float heightSum = 0.0f;
        glm::vec4 colorSum(0.0f);
        glm::vec3 normalSum(0.0f);
        for (const std::uint32_t index : indices) {
            heightSum += mesh.vertices[index].position.y;
            colorSum += mesh.vertices[index].color;
            normalSum += mesh.vertices[index].normal;
        }
        const float averageHeight = heightSum / static_cast<float>(indices.size());
        const glm::vec4 averageColor = colorSum / static_cast<float>(indices.size());
        const glm::vec3 averageNormal =
            glm::length(normalSum) <= std::numeric_limits<float>::epsilon()
                ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::normalize(normalSum);
        for (const std::uint32_t index : indices) {
            mesh.vertices[index].position.y = averageHeight;
            mesh.vertices[index].color = averageColor;
            mesh.vertices[index].normal = averageNormal;
        }
    }
}

bool metadataContainsPoint(const TerrainTileMetadata& tile, const glm::vec2& point) {
    const glm::vec2 halfSize(tile.areaSize * 0.5f);
    const glm::vec2 minimum = tile.gridPosition - halfSize;
    const glm::vec2 maximum = tile.gridPosition + halfSize;
    constexpr float epsilon = 0.0001f;
    return point.x >= minimum.x - epsilon && point.y >= minimum.y - epsilon &&
        point.x <= maximum.x + epsilon && point.y <= maximum.y + epsilon;
}

bool coveredByHigherResolutionTiles(
    const TerrainTileMetadata& candidate,
    const std::vector<ParsedTile>& selectedTiles
) {
    const glm::vec2 halfSize(candidate.areaSize * 0.5f);
    const glm::vec2 minimum = candidate.gridPosition - halfSize;
    const glm::vec2 maximum = candidate.gridPosition + halfSize;
    const std::array<glm::vec2, 5> probePoints = {{
        minimum,
        glm::vec2(maximum.x, minimum.y),
        glm::vec2(minimum.x, maximum.y),
        maximum,
        candidate.gridPosition
    }};
    return std::all_of(
        probePoints.begin(),
        probePoints.end(),
        [&candidate, &selectedTiles](const glm::vec2& point) {
            return std::any_of(
                selectedTiles.begin(),
                selectedTiles.end(),
                [&candidate, &point](const ParsedTile& selected) {
                    return selected.metadata.lod > candidate.lod &&
                        metadataContainsPoint(selected.metadata, point);
                }
            );
        }
    );
}

} // namespace

TerrainTile::TerrainTile(
    TerrainTileMetadata metadata,
    std::vector<std::uint16_t> heights,
    float worldScale,
    float maximumHeight
)
    : metadata_(std::move(metadata)), heights_(std::move(heights)) {
    constexpr std::size_t expectedSamples =
        static_cast<std::size_t>(kTerrainHeightmapResolution) *
        kTerrainHeightmapResolution;
    if (heights_.size() != expectedSamples) {
        throw std::invalid_argument("TerrainTile requires a 256x256 height sample table");
    }

    const float worldExtent = worldScale * kTerrainWorldExtentMultiplier;
    const glm::vec2 worldCenter =
        metadata_.gridPosition / kTerrainGridSize * worldExtent;
    const float worldSize =
        metadata_.areaSize / kTerrainGridSize * worldExtent;
    const auto minimumIt = std::min_element(heights_.begin(), heights_.end());
    const auto maximumIt = std::max_element(heights_.begin(), heights_.end());
    const float minimumY = worldHeight(*minimumIt, maximumHeight);
    const float maximumY = worldHeight(*maximumIt, maximumHeight);
    boundsMinimum_ = glm::vec3(
        worldCenter.x - worldSize * 0.5f,
        minimumY,
        worldCenter.y - worldSize * 0.5f
    );
    boundsMaximum_ = glm::vec3(
        worldCenter.x + worldSize * 0.5f,
        maximumY,
        worldCenter.y + worldSize * 0.5f
    );
}

bool TerrainTile::containsWorldPoint(const glm::vec2& worldPosition) const {
    return worldPosition.x >= boundsMinimum_.x &&
        worldPosition.x <= boundsMaximum_.x &&
        worldPosition.y >= boundsMinimum_.z &&
        worldPosition.y <= boundsMaximum_.z;
}

std::optional<float> TerrainTile::heightAtWorld(
    const glm::vec2& worldPosition,
    float worldScale,
    float maximumHeight
) const {
    if (!containsWorldPoint(worldPosition)) {
        return std::nullopt;
    }

    const float worldExtent = worldScale * kTerrainWorldExtentMultiplier;
    const glm::vec2 worldCenter =
        metadata_.gridPosition / kTerrainGridSize * worldExtent;
    const float worldSize = metadata_.areaSize / kTerrainGridSize * worldExtent;
    if (worldSize <= std::numeric_limits<float>::epsilon()) {
        return std::nullopt;
    }

    const glm::vec2 normalized = glm::clamp(
        (worldPosition - (worldCenter - glm::vec2(worldSize * 0.5f))) / worldSize,
        glm::vec2(0.0f),
        glm::vec2(1.0f)
    );
    const float sampleX = normalized.x * static_cast<float>(kTerrainHeightmapResolution - 1);
    const float sampleZ = normalized.y * static_cast<float>(kTerrainHeightmapResolution - 1);
    const std::uint32_t x0 = static_cast<std::uint32_t>(std::floor(sampleX));
    const std::uint32_t z0 = static_cast<std::uint32_t>(std::floor(sampleZ));
    const std::uint32_t x1 = std::min(x0 + 1, kTerrainHeightmapResolution - 1);
    const std::uint32_t z1 = std::min(z0 + 1, kTerrainHeightmapResolution - 1);
    const float tx = sampleX - static_cast<float>(x0);
    const float tz = sampleZ - static_cast<float>(z0);
    const float top = glm::mix(
        static_cast<float>(sample(x0, z0)),
        static_cast<float>(sample(x1, z0)),
        tx
    );
    const float bottom = glm::mix(
        static_cast<float>(sample(x0, z1)),
        static_cast<float>(sample(x1, z1)),
        tx
    );
    return worldHeight(
        static_cast<std::uint16_t>(std::clamp(glm::mix(top, bottom, tz), 0.0f, 65535.0f)),
        maximumHeight
    );
}

std::optional<float> TerrainTile::renderedHeightAtWorld(
    const glm::vec2& worldPosition,
    float worldScale,
    float maximumHeight,
    std::uint32_t sampleStride
) const {
    if (!containsWorldPoint(worldPosition)) {
        return std::nullopt;
    }

    const float worldExtent = worldScale * kTerrainWorldExtentMultiplier;
    const glm::vec2 worldCenter =
        metadata_.gridPosition / kTerrainGridSize * worldExtent;
    const float worldSize = metadata_.areaSize / kTerrainGridSize * worldExtent;
    if (worldSize <= std::numeric_limits<float>::epsilon()) {
        return std::nullopt;
    }

    sampleStride = std::clamp(
        sampleStride,
        1u,
        kTerrainHeightmapResolution - 1
    );
    const glm::vec2 normalized = glm::clamp(
        (worldPosition - (worldCenter - glm::vec2(worldSize * 0.5f))) / worldSize,
        glm::vec2(0.0f),
        glm::vec2(1.0f)
    );
    const float sampleX = normalized.x *
        static_cast<float>(kTerrainHeightmapResolution - 1);
    const float sampleZ = normalized.y *
        static_cast<float>(kTerrainHeightmapResolution - 1);
    const std::uint32_t x0 =
        static_cast<std::uint32_t>(std::floor(sampleX)) / sampleStride * sampleStride;
    const std::uint32_t z0 =
        static_cast<std::uint32_t>(std::floor(sampleZ)) / sampleStride * sampleStride;
    const std::uint32_t x1 = std::min(
        x0 + sampleStride,
        kTerrainHeightmapResolution - 1
    );
    const std::uint32_t z1 = std::min(
        z0 + sampleStride,
        kTerrainHeightmapResolution - 1
    );
    const float tx = x1 == x0
        ? 0.0f
        : (sampleX - static_cast<float>(x0)) /
            static_cast<float>(x1 - x0);
    const float tz = z1 == z0
        ? 0.0f
        : (sampleZ - static_cast<float>(z0)) /
            static_cast<float>(z1 - z0);

    const glm::vec3 first = position(x0, z0, worldScale, maximumHeight);
    const glm::vec3 second = position(x0, z1, worldScale, maximumHeight);
    const glm::vec3 third = position(x1, z0, worldScale, maximumHeight);
    const glm::vec3 fourth = position(x1, z1, worldScale, maximumHeight);
    const glm::vec3 firstDiagonal = first - fourth;
    const glm::vec3 secondDiagonal = second - third;
    const float firstDiagonalLengthSquared = glm::dot(
        firstDiagonal,
        firstDiagonal
    );
    const float secondDiagonalLengthSquared = glm::dot(
        secondDiagonal,
        secondDiagonal
    );
    const float diagonalDifference = std::abs(
        firstDiagonalLengthSquared - secondDiagonalLengthSquared
    );
    const float diagonalTolerance = std::max(
        0.000001f,
        std::max(firstDiagonalLengthSquared, secondDiagonalLengthSquared) *
            0.000001f
    );
    const std::uint32_t cellX = x0 / sampleStride;
    const std::uint32_t cellZ = z0 / sampleStride;
    const bool useFirstDiagonal =
        firstDiagonalLengthSquared + diagonalTolerance <
            secondDiagonalLengthSquared ||
        (diagonalDifference <= diagonalTolerance && ((cellX + cellZ) & 1u) == 0u);

    if (useFirstDiagonal) {
        if (tz >= tx) {
            return first.y * (1.0f - tz) +
                second.y * (tz - tx) + fourth.y * tx;
        }
        return first.y * (1.0f - tx) +
            fourth.y * tz + third.y * (tx - tz);
    }
    if (tx + tz <= 1.0f) {
        return first.y * (1.0f - tx - tz) +
            second.y * tz + third.y * tx;
    }
    return second.y * (1.0f - tx) +
        fourth.y * (tx + tz - 1.0f) + third.y * (1.0f - tz);
}

std::uint16_t TerrainTile::sample(std::uint32_t x, std::uint32_t z) const {
    x = std::min(x, kTerrainHeightmapResolution - 1);
    z = std::min(z, kTerrainHeightmapResolution - 1);
    return heights_[static_cast<std::size_t>(z) * kTerrainHeightmapResolution + x];
}

float TerrainTile::worldHeight(std::uint16_t sampleValue, float maximumHeight) const {
    return static_cast<float>(sampleValue) / 65535.0f * maximumHeight;
}

glm::vec3 TerrainTile::position(
    std::uint32_t x,
    std::uint32_t z,
    float worldScale,
    float maximumHeight
) const {
    const float worldExtent = worldScale * kTerrainWorldExtentMultiplier;
    const glm::vec2 worldCenter =
        metadata_.gridPosition / kTerrainGridSize * worldExtent;
    const float worldSize =
        metadata_.areaSize / kTerrainGridSize * worldExtent;
    const float normalizedX = static_cast<float>(x) /
        static_cast<float>(kTerrainHeightmapResolution - 1);
    const float normalizedZ = static_cast<float>(z) /
        static_cast<float>(kTerrainHeightmapResolution - 1);
    return glm::vec3(
        worldCenter.x + (normalizedX - 0.5f) * worldSize,
        worldHeight(sample(x, z), maximumHeight),
        worldCenter.y + (normalizedZ - 0.5f) * worldSize
    );
}

void TerrainTile::appendMesh(
    std::uint32_t sampleStride,
    float worldScale,
    float maximumHeight,
    std::vector<Vertex>& vertices,
    std::vector<std::uint32_t>& indices
) const {
    sampleStride = std::clamp(sampleStride, 1u, kTerrainHeightmapResolution - 1);
    std::vector<std::uint32_t> sampleCoordinates;
    for (std::uint32_t sampleCoordinate = 0;
         sampleCoordinate < kTerrainHeightmapResolution - 1;
         sampleCoordinate += sampleStride) {
        sampleCoordinates.push_back(sampleCoordinate);
    }
    if (sampleCoordinates.empty() || sampleCoordinates.back() != kTerrainHeightmapResolution - 1) {
        sampleCoordinates.push_back(kTerrainHeightmapResolution - 1);
    }

    const std::uint32_t rowSize = static_cast<std::uint32_t>(sampleCoordinates.size());
    const std::size_t vertexStart = vertices.size();
    const float worldExtent = worldScale * kTerrainWorldExtentMultiplier;
    const float tileWorldSize = metadata_.areaSize / kTerrainGridSize * worldExtent;
    vertices.reserve(vertices.size() +
        static_cast<std::size_t>(rowSize) * rowSize);
    for (const std::uint32_t z : sampleCoordinates) {
        for (const std::uint32_t x : sampleCoordinates) {
            const glm::vec3 current = position(x, z, worldScale, maximumHeight);
            const glm::vec3 left = position(
                x == 0 ? 0 : x - 1,
                z,
                worldScale,
                maximumHeight
            );
            const glm::vec3 right = position(
                x + 1 >= kTerrainHeightmapResolution
                    ? kTerrainHeightmapResolution - 1
                    : x + 1,
                z,
                worldScale,
                maximumHeight
            );
            const glm::vec3 down = position(
                x,
                z == 0 ? 0 : z - 1,
                worldScale,
                maximumHeight
            );
            const glm::vec3 up = position(
                x,
                z + 1 >= kTerrainHeightmapResolution
                    ? kTerrainHeightmapResolution - 1
                    : z + 1,
                worldScale,
                maximumHeight
            );
            glm::vec3 normal = glm::cross(up - down, right - left);
            if (glm::length(normal) <= std::numeric_limits<float>::epsilon()) {
                normal = glm::vec3(0.0f, 1.0f, 0.0f);
            } else {
                normal = glm::normalize(normal);
            }
            Vertex vertex{
                current,
                normal,
                glm::vec2(
                    static_cast<float>(x) /
                        static_cast<float>(kTerrainHeightmapResolution - 1),
                    static_cast<float>(z) /
                        static_cast<float>(kTerrainHeightmapResolution - 1)
                ),
                glm::vec4(
                    glm::clamp(metadata_.materialInfo.textureScale.x, 0.05f, 2.0f),
                    glm::clamp(metadata_.materialInfo.textureScale.y, 0.05f, 2.0f),
                    glm::clamp(metadata_.materialInfo.paletteBias, 0.0f, 1.0f),
                    glm::clamp(metadata_.materialInfo.paletteContrast, 0.2f, 1.63f)
                )
            };
            vertex.terrainMapping = glm::vec4(static_cast<float>(metadata_.materialTile), tileWorldSize, 0.0f, 0.0f);
            vertices.push_back(vertex);
        }
    }

    indices.reserve(indices.size() +
        static_cast<std::size_t>(rowSize - 1) * (rowSize - 1) * 6);
    for (std::uint32_t z = 0; z + 1 < rowSize; ++z) {
        for (std::uint32_t x = 0; x + 1 < rowSize; ++x) {
            const std::uint32_t first = static_cast<std::uint32_t>(
                vertexStart + static_cast<std::size_t>(z) * rowSize + x
            );
            const std::uint32_t second = first + rowSize;
            const std::uint32_t third = first + 1;
            const std::uint32_t fourth = second + 1;

            // Always using the same diagonal makes a coarse heightfield read
            // as a collection of long, straight triangular ridges. Select
            // the shorter diagonal in 3D so steep local features are split
            // along the less visible direction. The parity fallback keeps
            // genuinely equal cells from forming a long repeated diagonal.
            const glm::vec3 firstDiagonal =
                vertices[first].position - vertices[fourth].position;
            const glm::vec3 secondDiagonal =
                vertices[second].position - vertices[third].position;
            const float firstDiagonalLengthSquared = glm::dot(
                firstDiagonal,
                firstDiagonal
            );
            const float secondDiagonalLengthSquared = glm::dot(
                secondDiagonal,
                secondDiagonal
            );
            const float diagonalDifference = std::abs(
                firstDiagonalLengthSquared - secondDiagonalLengthSquared
            );
            const float diagonalTolerance = std::max(
                0.000001f,
                std::max(firstDiagonalLengthSquared, secondDiagonalLengthSquared) *
                    0.000001f
            );
            const bool useFirstDiagonal = firstDiagonalLengthSquared + diagonalTolerance <
                    secondDiagonalLengthSquared ||
                (diagonalDifference <= diagonalTolerance && ((x + z) & 1u) == 0u);

            if (useFirstDiagonal) {
                indices.insert(indices.end(), {
                    first, second, fourth,
                    first, fourth, third
                });
            } else {
                indices.insert(indices.end(), {
                    first, second, third,
                    second, fourth, third
                });
            }
        }
    }
}

TerrainChunk::TerrainChunk(std::uint32_t lod, glm::ivec2 coordinate)
    : lod_(lod), coordinate_(coordinate),
      boundsMinimum_(std::numeric_limits<float>::max()),
      boundsMaximum_(std::numeric_limits<float>::lowest()) {}

void TerrainChunk::addTile(TerrainTile tile) {
    boundsMinimum_ = glm::min(boundsMinimum_, tile.boundsMinimum());
    boundsMaximum_ = glm::max(boundsMaximum_, tile.boundsMaximum());
    tiles_.push_back(std::move(tile));
}

void TerrainChunk::appendMesh(
    std::uint32_t sampleStride,
    float worldScale,
    float maximumHeight,
    TerrainMeshData& mesh
) const {
    TerrainChunkMesh chunkMesh;
    chunkMesh.lod = lod_;
    chunkMesh.coordinate = coordinate_;
    chunkMesh.tileCount = static_cast<std::uint32_t>(tiles_.size());
    chunkMesh.indexOffset = mesh.indices.size();
    chunkMesh.boundsMinimum = boundsMinimum_;
    chunkMesh.boundsMaximum = boundsMaximum_;
    for (const TerrainTile& tile : tiles_) {
        tile.appendMesh(
            sampleStride,
            worldScale,
            maximumHeight,
            mesh.vertices,
            mesh.indices
        );
    }
    chunkMesh.indexCount = mesh.indices.size() - chunkMesh.indexOffset;
    mesh.chunks.push_back(chunkMesh);
}

namespace {
// One shared topology for the walkable terrain, rendered geometry and height
// probes. The radius grows geometrically beyond the level clearing.
constexpr std::uint32_t kMeadowSectors = 144;
constexpr double kMeadowAngle = 2.0 * std::numbers::pi / kMeadowSectors;
const auto meadowRadii = [] {
    std::vector<float> radii;
    for (double r = 2; r < 25; r += 2.3) radii.push_back(static_cast<float>(r));
    for (double r = 25; r < 230; r *= 1.055) radii.push_back(static_cast<float>(r));
    return radii;
}();
const auto meadowAxes = [] {
    std::array<glm::vec2, kMeadowSectors> axes;
    for (unsigned i = 0; i < axes.size(); ++i) {
        axes[i] = {static_cast<float>(std::cos(i * kMeadowAngle)), static_cast<float>(std::sin(i * kMeadowAngle))};
    }
    return axes;
}();

std::optional<float> meadowSurface(glm::vec2 p, std::span<const float> heights) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y)) return std::nullopt;
    if (glm::dot(p, p) < 24.0f * 24.0f) return 10.0f;

    // Resolve p into distances along the two bounding rays. Their sum is
    // constant on the chord of a ring, even between the sector vertices.
    const int sector = static_cast<int>(std::floor(std::atan2(p.y, p.x) / kMeadowAngle));
    const unsigned i = (sector + int(kMeadowSectors)) % kMeadowSectors;
    const unsigned j = (i + 1) % kMeadowSectors;
    // Project in double precision. The angle between adjacent rays is just
    // 2.5 degrees, so a float inverse can misclassify the outermost vertices.
    const glm::dvec2 uv = glm::inverse(glm::dmat2(meadowAxes[i], meadowAxes[j])) * glm::dvec2(p);
    const float radius = static_cast<float>(uv.x + uv.y);
    if (radius > meadowRadii.back() + 0.0001f) return std::nullopt;
    const float r = std::min(meadowRadii.back(), radius);
    const auto it = std::lower_bound(meadowRadii.begin(), meadowRadii.end(), r);
    const auto outer = (it - meadowRadii.begin()) * kMeadowSectors;
    const auto inner = outer - kMeadowSectors;
    const float t = (r - it[-1]) / (*it - it[-1]);
    if (uv.y <= it[-1] * (1.0f - t)) {
        const float h = heights[inner + i];
        return h + (heights[outer + i] - h) * t + (heights[inner + j] - h) * static_cast<float>(uv.y / it[-1]);
    }
    const float h = heights[outer + j];
    return h + (heights[inner + j] - h) * (1.0f - t) + (heights[outer + i] - h) * static_cast<float>(uv.x / *it);
}

TerrainMeshData meadowDisc(const Meadow& recipe, std::span<const float> heights,
                           const std::atomic<bool>* cancelled) {
    TerrainMeshData mesh;
    mesh.vertices.reserve(1 + heights.size());
    mesh.indices.reserve(6 * heights.size() - 3 * kMeadowSectors);
    mesh.vertices.push_back({{0, 10, 0}, {0, 1, 0}, {}, glm::vec4(1)});
    auto& chunk = mesh.chunks.emplace_back();
    chunk.tileCount = 1;
    chunk.boundsMinimum = chunk.boundsMaximum = mesh.vertices.front().position;
    constexpr glm::vec2 dx{0.6f, 0}, dz{0, 0.6f};
    for (float radius : meadowRadii) {
        if (loadCancelled(cancelled)) return {};
        const auto ring = static_cast<std::uint32_t>(mesh.vertices.size());
        for (unsigned i = 0; i < kMeadowSectors; ++i) {
            const unsigned j = (i + 1) % kMeadowSectors;
            const auto p = meadowAxes[i] * radius;
            const auto n = glm::normalize(glm::vec3(recipe.height(p - dx) - recipe.height(p + dx),
                1.2f, recipe.height(p - dz) - recipe.height(p + dz)));
            const glm::vec3 point(p.x, heights[ring - 1 + i], p.y);
            mesh.vertices.push_back({point, n, {}, glm::vec4(1)});
            chunk.boundsMinimum = glm::min(chunk.boundsMinimum, point);
            chunk.boundsMaximum = glm::max(chunk.boundsMaximum, point);
            if (ring == 1) {
                mesh.indices.insert(mesh.indices.end(), {0u, ring + j, ring + i});
            } else {
                const auto inner = ring - kMeadowSectors;
                mesh.indices.insert(mesh.indices.end(), {inner + i, inner + j, ring + i,
                                                        ring + i, inner + j, ring + j});
            }
        }
    }
    chunk.indexCount = mesh.indices.size();
    return mesh;
}
} // namespace

std::unique_ptr<TerrainScene> TerrainScene::generateMeadow(
    const Meadow& recipe, const std::atomic<bool>* cancelled
) {
    if (loadCancelled(cancelled)) return {};
    auto scene = std::unique_ptr<TerrainScene>(new TerrainScene());
    scene->meadow_ = std::make_shared<const Meadow>(recipe);
    const float radius = meadowRadii.back();
    scene->meadowHeights_.reserve(meadowRadii.size() * kMeadowSectors);
    for (float r : meadowRadii) {
        if (loadCancelled(cancelled)) return {};
        for (const auto axis : meadowAxes) scene->meadowHeights_.push_back(recipe.height(r * axis));
    }
    const auto [lo, hi] = std::minmax_element(scene->meadowHeights_.begin(), scene->meadowHeights_.end());
    scene->boundsMinimum_ = {-radius, *lo, -radius};
    scene->boundsMaximum_ = {radius, *hi, radius};
    scene->header_ = {2 * radius * kTerrainGridSize / kTerrainWorldExtentMultiplier, *hi, 1.0f, 1};
    return scene;
}

std::unique_ptr<TerrainScene> TerrainScene::load(
    const std::filesystem::path& tscbPath,
    const std::filesystem::path& terrainRoot,
    const std::filesystem::path& waterRoot,
    const std::atomic<bool>* cancelled
) {
    if (loadCancelled(cancelled)) return nullptr;
    const std::vector<char> data = readBinaryFile(tscbPath);
    requireRange(data, 0, kTscbHeaderSize, "header");
    if (std::string(data.data(), data.data() + 4) != "TSCB") {
        throw std::runtime_error("invalid TSCB signature: " + tscbPath.string());
    }
    if (readU32BE(data, 0x04) != 0x0A000000u) {
        throw std::runtime_error("unsupported TSCB version: " + tscbPath.string());
    }
    if (readU32BE(data, 0x08) != 1u) {
        throw std::runtime_error("unsupported TSCB scene marker: " + tscbPath.string());
    }

    auto scene = std::unique_ptr<TerrainScene>(new TerrainScene());
    scene->header_.worldScale = readF32BE(data, 0x10);
    scene->header_.maximumHeight = readF32BE(data, 0x14);
    const std::uint32_t materialCount = readU32BE(data, 0x18);
    scene->header_.areaCount = readU32BE(data, 0x1c);
    scene->header_.tileSize = readF32BE(data, 0x28);
    if (scene->header_.worldScale <= 0.0f ||
        scene->header_.maximumHeight <= 0.0f ||
        scene->header_.tileSize <= 0.0f) {
        throw std::runtime_error("TSCB has invalid terrain scale values");
    }

    const std::uint32_t materialSectionSize = readU32BE(data, 0x30);
    if (materialCount == 0) {
        throw std::runtime_error("TSCB contains no terrain material records");
    }
    requireRange(
        data,
        kTscbHeaderSize,
        static_cast<std::size_t>(materialCount) * sizeof(std::uint32_t),
        "material lookup table"
    );
    scene->materialInfos_.reserve(materialCount);
    for (std::uint32_t index = 0; index < materialCount; ++index) {
        const std::size_t lookupOffset =
            kTscbHeaderSize + static_cast<std::size_t>(index) * sizeof(std::uint32_t);
        const std::size_t entryOffset = lookupOffset + readU32BE(data, lookupOffset);
        requireRange(data, entryOffset, kTscbMaterialRecordSize, "material entry");

        TerrainMaterialInfo material;
        material.index = readU32BE(data, entryOffset + 0x00);
        material.textureScale = glm::vec2(
            readF32BE(data, entryOffset + 0x04),
            readF32BE(data, entryOffset + 0x08)
        );
        material.paletteBias = readF32BE(data, entryOffset + 0x0c);
        material.paletteContrast = readF32BE(data, entryOffset + 0x10);
        if (material.index >= materialCount) {
            throw std::runtime_error("TSCB contains an invalid terrain material index");
        }
        scene->materialInfos_.push_back(material);
    }

    const std::size_t areaLookupOffset =
        kTscbHeaderSize - sizeof(std::uint32_t) + materialSectionSize;
    requireRange(
        data,
        areaLookupOffset,
        static_cast<std::size_t>(scene->header_.areaCount) * sizeof(std::uint32_t),
        "area lookup table"
    );
    std::vector<ParsedTile> parsedTiles;
    parsedTiles.reserve(scene->header_.areaCount);
    std::vector<WaterTileData> parsedWaterTiles;
    parsedWaterTiles.reserve(scene->header_.areaCount);
    const std::filesystem::path grassRoot = terrainRoot / "terrain_grass";
    const bool hasGrassDirectory = std::filesystem::is_directory(grassRoot);
    for (std::uint32_t index = 0; index < scene->header_.areaCount; ++index) {
        if (loadCancelled(cancelled)) return nullptr;
        const std::size_t lookupOffset =
            areaLookupOffset + static_cast<std::size_t>(index) * sizeof(std::uint32_t);
        const std::size_t entryOffset = lookupOffset + readU32BE(data, lookupOffset);
        requireRange(data, entryOffset, 0x30, "area entry");

        TerrainTileMetadata metadata;
        metadata.gridPosition = glm::vec2(
            readF32BE(data, entryOffset + 0x00),
            readF32BE(data, entryOffset + 0x04)
        );
        metadata.areaSize = readF32BE(data, entryOffset + 0x08);
        metadata.minimumHeight = readF32BE(data, entryOffset + 0x0c);
        metadata.maximumHeight = readF32BE(data, entryOffset + 0x10);
        metadata.minimumWaterHeight = readF32BE(data, entryOffset + 0x14);
        metadata.maximumWaterHeight = readF32BE(data, entryOffset + 0x18);
        metadata.areaFlags = readU32BE(data, entryOffset + 0x1c);
        metadata.lod = lodFromFileBase(
            readRelativeString(data, entryOffset, readU32BE(data, entryOffset + 0x20))
        );
        metadata.fileBase = readRelativeString(
            data,
            entryOffset,
            readU32BE(data, entryOffset + 0x20)
        );

        // Preserve the height-mesh metadata for existing callers. Surface
        // shading reads the material sample grid instead.
        const float averageHeight = glm::clamp(
            (metadata.minimumHeight + metadata.maximumHeight) * 0.5f,
            0.0f,
            1.0f
        );
        const std::uint32_t heightBand = static_cast<std::uint32_t>(
            averageHeight * static_cast<float>(materialCount - 1)
        );
        const std::uint32_t selectedMaterial =
            (heightBand + metadata.areaFlags * 17u) % materialCount;
        const auto materialIt = std::find_if(
            scene->materialInfos_.begin(),
            scene->materialInfos_.end(),
            [selectedMaterial](const TerrainMaterialInfo& material) {
                return material.index == selectedMaterial;
            }
        );
        if (materialIt == scene->materialInfos_.end()) {
            throw std::runtime_error("TSCB material lookup is missing a referenced index");
        }
        metadata.materialIndex = materialIt->index;
        metadata.materialInfo = *materialIt;

        if (hasGrassDirectory) {
            const auto path = findSurfaceTilePath(grassRoot, metadata.fileBase, ".grass.extm");
            if (!path.empty()) {
                const auto bytes = readBinaryFile(path);
                if (bytes.size() != kTerrainGrassResolution * kTerrainGrassResolution * 4u) {
                    throw std::runtime_error(
                        "grass map must contain exactly 64x64 height/RGB samples: " + path.string()
                    );
                }
                const auto [minimum, maximum] = surfaceArea(metadata, scene->header_.worldScale);
                if (!glm::all(glm::lessThan(minimum, maximum))) {
                    throw std::runtime_error("grass map has invalid bounds: " + path.string());
                }
                indexSurfaceTile(scene->grassTilesByCell_, minimum, maximum, scene->grassTiles_.size());
                scene->grassTiles_.push_back({
                    minimum, maximum, metadata.lod, {bytes.begin(), bytes.end()}
                });
            }
        }

        const auto watermapPath = findSurfaceTilePath(waterRoot, metadata.fileBase, ".water.extm");
        if (!watermapPath.empty()) {
            try {
                std::vector<WaterSample> waterSamples = loadWaterSamples(watermapPath);
                const bool containsWater = std::any_of(
                    waterSamples.begin(),
                    waterSamples.end(),
                    [](const WaterSample& sample) {
                        // 0 and 1 are the BOTW no-surface sentinel values.
                        return sample.height > 1;
                    }
                );
                if (containsWater) {
                    TerrainTileMetadata waterMetadata = metadata;
                    waterMetadata.sourcePath = watermapPath;
                    parsedWaterTiles.push_back({
                        std::move(waterMetadata),
                        std::move(waterSamples)
                    });
                }
            } catch (const std::exception& error) {
                throw std::runtime_error(
                    "failed to load water tile " + metadata.fileBase + ": " + error.what()
                );
            }
        }

        const std::filesystem::path heightmapPath = findHeightmapPath(
            terrainRoot,
            metadata.fileBase
        );
        if (heightmapPath.empty()) {
            continue;
        }
        try {
            parsedTiles.push_back({
                std::move(metadata),
                loadHeightSamples(heightmapPath)
            });
            parsedTiles.back().metadata.sourcePath = heightmapPath;
        } catch (const std::exception& error) {
            throw std::runtime_error(
                "failed to load terrain tile " + metadata.fileBase + ": " + error.what()
            );
        }
    }

    std::sort(
        parsedWaterTiles.begin(),
        parsedWaterTiles.end(),
        [](const WaterTileData& left, const WaterTileData& right) {
            if (left.metadata.gridPosition.y != right.metadata.gridPosition.y) {
                return left.metadata.gridPosition.y < right.metadata.gridPosition.y;
            }
            return left.metadata.gridPosition.x < right.metadata.gridPosition.x;
        }
    );
    scene->waterTiles_ = std::move(parsedWaterTiles);
    for (std::size_t index = 0; index < scene->waterTiles_.size(); ++index) {
        const auto [minimum, maximum] =
            surfaceArea(scene->waterTiles_[index].metadata, scene->header_.worldScale);
        if (glm::all(glm::lessThan(minimum, maximum))) {
            indexSurfaceTile(scene->waterTilesByCell_, minimum, maximum, index);
        }
    }

    if (parsedTiles.empty()) {
        throw std::runtime_error(
            "TSCB parsed successfully but no referenced .hght files were found under " +
            terrainRoot.string()
        );
    }

    // If several resolutions are present, keep the finest loaded tile where
    // it completely covers a coarser tile. This prevents overlapping LOD
    // meshes while still allowing a partial high-resolution extraction to
    // fall back to coarser data.
    std::sort(
        parsedTiles.begin(),
        parsedTiles.end(),
        [](const ParsedTile& left, const ParsedTile& right) {
            if (left.metadata.lod != right.metadata.lod) {
                return left.metadata.lod > right.metadata.lod;
            }
            return left.metadata.fileBase < right.metadata.fileBase;
        }
    );
    std::vector<ParsedTile> selectedTiles;
    selectedTiles.reserve(parsedTiles.size());
    for (ParsedTile& candidate : parsedTiles) {
        const bool covered = coveredByHigherResolutionTiles(
            candidate.metadata,
            selectedTiles
        );
        if (!covered) {
            selectedTiles.push_back(std::move(candidate));
        }
    }

    // Filter the resident heightfield before creating bounds, queries, render
    // geometry and the physics mesh, so player/grass heights stay consistent.
    smoothTerrainHeights(selectedTiles, cancelled);
    if (loadCancelled(cancelled)) return nullptr;

    using ChunkKey = std::tuple<std::uint32_t, int, int>;
    std::map<ChunkKey, std::size_t> chunkIndices;
    for (ParsedTile& parsed : selectedTiles) {
        if (loadCancelled(cancelled)) return nullptr;
        const auto materialPath = findSurfaceTilePath(terrainRoot / "terrain", parsed.metadata.fileBase, ".mate");
        if (!materialPath.empty()) {
            constexpr auto sampleCount = kTerrainMaterialResolution * kTerrainMaterialResolution;
            static_assert(sizeof(TerrainMaterialSample) == 4);
            try {
                const auto bytes = readBinaryFile(materialPath);
                if (bytes.size() != sampleCount * sizeof(TerrainMaterialSample)) {
                    throw std::runtime_error("expected a 256x256 grid of four-byte samples");
                }
                auto& samples = scene->materialTiles_.emplace_back(sampleCount);
                std::memcpy(samples.data(), bytes.data(), bytes.size());
                parsed.metadata.materialTile = static_cast<int>(scene->materialTiles_.size() - 1);
            } catch (const std::runtime_error& error) {
                std::cerr << "warning: skipped material map '" << materialPath.string()
                          << "': " << error.what() << '\n';
            }
        }
        const float chunkSpan = parsed.metadata.areaSize * 2.0f;
        const int chunkX = static_cast<int>(std::floor(
            (parsed.metadata.gridPosition.x + scene->header_.tileSize * 0.5f) /
            chunkSpan
        ));
        const int chunkZ = static_cast<int>(std::floor(
            (parsed.metadata.gridPosition.y + scene->header_.tileSize * 0.5f) /
            chunkSpan
        ));
        const ChunkKey key{parsed.metadata.lod, chunkX, chunkZ};
        auto [it, inserted] = chunkIndices.emplace(key, scene->chunks_.size());
        if (inserted) {
            scene->chunks_.emplace_back(
                parsed.metadata.lod,
                glm::ivec2(chunkX, chunkZ)
            );
        }
        scene->chunks_[it->second].addTile(TerrainTile(
            std::move(parsed.metadata),
            std::move(parsed.heights),
            scene->header_.worldScale,
            scene->header_.maximumHeight
        ));
    }

    std::sort(
        scene->chunks_.begin(),
        scene->chunks_.end(),
        [](const TerrainChunk& left, const TerrainChunk& right) {
            if (left.lod() != right.lod()) {
                return left.lod() < right.lod();
            }
            if (left.coordinate().y != right.coordinate().y) {
                return left.coordinate().y < right.coordinate().y;
            }
            return left.coordinate().x < right.coordinate().x;
        }
    );
    scene->boundsMinimum_ = scene->chunks_.front().boundsMinimum();
    scene->boundsMaximum_ = scene->chunks_.front().boundsMaximum();
    for (const TerrainChunk& chunk : scene->chunks_) {
        scene->boundsMinimum_ = glm::min(scene->boundsMinimum_, chunk.boundsMinimum());
        scene->boundsMaximum_ = glm::max(scene->boundsMaximum_, chunk.boundsMaximum());
    }
    return scene;
}

TerrainMaterialLayers TerrainScene::buildMaterialLayers(const std::array<int, 256>& albedoLayers) const {
    TerrainMaterialLayers result;
    result.layerForTile.resize(materialTiles_.size(), -1);
    std::bitset<256> missing;
    for (std::size_t tileIndex = 0; tileIndex < materialTiles_.size(); ++tileIndex) {
        const auto& samples = materialTiles_[tileIndex];
        bool complete = true;
        for (const auto& sample : samples) {
            if (sample.firstWeight != 0 && albedoLayers[sample.firstId] < 0) {
                missing.set(sample.firstId);
                complete = false;
            }
            if (sample.firstWeight != 255 && albedoLayers[sample.secondId] < 0) {
                missing.set(sample.secondId);
                complete = false;
            }
        }
        if (!complete) continue;
        const auto layer = result.count++;
        result.layerForTile[tileIndex] = static_cast<int>(layer);
        constexpr int size = kTerrainMaterialResolution;
        constexpr int padded = kTerrainMaterialPaddedResolution;
        result.pixels.resize(static_cast<std::size_t>(result.count) * padded * padded * 4);
        for (int z = 0; z < size; ++z) {
            for (int x = 0; x < size; ++x) {
                const auto& sample = samples[z * size + x];
                const auto offset = (static_cast<std::size_t>(layer) * padded * padded +
                    (z + 1) * padded + x + 1) * 4;
                // Ignore IDs with zero influence. Active IDs are compact array layers.
                result.pixels[offset] = sample.firstWeight == 0 ? 0 :
                    static_cast<std::uint8_t>(albedoLayers[sample.firstId]);
                result.pixels[offset + 1] = sample.firstWeight == 255 ? 0 :
                    static_cast<std::uint8_t>(albedoLayers[sample.secondId]);
                result.pixels[offset + 2] = sample.firstWeight;
                result.pixels[offset + 3] = sample.unknown;
            }
        }
    }

    // Copy categorical samples into a one-texel gutter. Equal-size tiles
    // share a texel-center grid, including the diagonal sample at corners.
    using TileKey = std::tuple<float, float, float>;
    std::map<TileKey, int> layersByPosition;
    for (const auto& chunk : chunks_) {
        for (const auto& tile : chunk.tiles()) {
            const auto& meta = tile.metadata();
            if (meta.materialTile < 0) continue;
            const auto layer = result.layerForTile[meta.materialTile];
            if (layer >= 0) layersByPosition[{meta.areaSize, meta.gridPosition.x, meta.gridPosition.y}] = layer;
        }
    }
    constexpr int size = kTerrainMaterialResolution;
    constexpr int padded = kTerrainMaterialPaddedResolution;
    const auto pixel = [&](int layer, int x, int z) {
        const auto offset = (static_cast<std::size_t>(layer) * padded * padded + (z + 1) * padded + x + 1) * 4;
        return result.pixels.data() + offset;
    };
    for (const auto& entry : layersByPosition) {
        // Older OHOS Clang versions cannot capture structured bindings.
        const auto& position = entry.first;
        const float span = std::get<0>(position);
        const float centerX = std::get<1>(position);
        const float centerZ = std::get<2>(position);
        const int layer = entry.second;
        const auto writeGutter = [&](int x, int z) {
            const int dx = x < 0 ? -1 : (x == size ? 1 : 0);
            const int dz = z < 0 ? -1 : (z == size ? 1 : 0);
            const float neighborX = centerX + dx * span;
            const float neighborZ = centerZ + dz * span;
            int sourceX = x - dx * size;
            int sourceZ = z - dz * size;
            auto neighbor = layersByPosition.find({span, neighborX, neighborZ});
            // At a missing corner choose the same available axial tile from
            // either side. Outer edges fall through to their nearest sample.
            if (neighbor == layersByPosition.end() && (sourceX == 0 || sourceX == size - 1)) {
                const float edge = sourceX == 0 ? -span : span;
                neighbor = layersByPosition.find({span, neighborX + edge, neighborZ});
                if (neighbor != layersByPosition.end()) sourceX = size - 1 - sourceX;
            }
            if (neighbor == layersByPosition.end() && (sourceZ == 0 || sourceZ == size - 1)) {
                const float edge = sourceZ == 0 ? -span : span;
                neighbor = layersByPosition.find({span, neighborX, neighborZ + edge});
                if (neighbor != layersByPosition.end()) sourceZ = size - 1 - sourceZ;
            }
            const auto* sample = neighbor != layersByPosition.end() ? pixel(neighbor->second, sourceX, sourceZ) :
                pixel(layer, std::clamp(x, 0, size - 1), std::clamp(z, 0, size - 1));
            std::copy_n(sample, 4, pixel(layer, x, z));
        };
        for (int z = 0; z < size; ++z) {
            writeGutter(-1, z);
            writeGutter(size, z);
        }
        for (int x = -1; x <= size; ++x) {
            writeGutter(x, -1);
            writeGutter(x, size);
        }
    }
    for (std::size_t id = 0; id < missing.size(); ++id) {
        if (missing.test(id)) result.missingIds.push_back(static_cast<std::uint8_t>(id));
    }
    return result;
}

TerrainMacroAlbedo TerrainScene::bakeMacroAlbedo(const TerrainMaterialLayers& layers,
    const std::array<glm::vec4, 256>& palette, const std::atomic<bool>* cancelled) const {
    if (layers.count == 0 || loadCancelled(cancelled)) return {};

    constexpr float targetTexelSize = 4.0f;
    constexpr int maxResolution = 2048;
    const glm::vec2 minimum(boundsMinimum_.x, boundsMinimum_.z);
    const glm::vec2 extent = glm::max(glm::vec2(boundsMaximum_.x, boundsMaximum_.z) - minimum,
        glm::vec2(0.0001f));
    const float texelSize = std::max(targetTexelSize, std::max(extent.x, extent.y) / maxResolution);
    const glm::ivec2 dims = glm::clamp(glm::ivec2(glm::ceil(extent / texelSize)),
        glm::ivec2(2), glm::ivec2(maxResolution));
    const glm::vec2 worldPerPixel = extent / glm::vec2(dims);

    TerrainMacroAlbedo map;
    map.width = dims.x;
    map.height = dims.y;
    map.pixels.resize(static_cast<std::size_t>(map.width) * map.height * 4);
    if (std::any_of(palette.begin(), palette.end(), [](const glm::vec4& material) {
            return material.w > 0.0f;
        })) {
        map.rockCoverage.resize(map.pixels.size());
    }
    constexpr int padded = kTerrainMaterialPaddedResolution;
    const auto sample = [&](int layer, int x, int z) {
        const auto offset = (static_cast<std::size_t>(layer) * padded * padded + z * padded + x) * 4;
        const auto* pixel = layers.pixels.data() + offset;
        return glm::mix(palette[pixel[1]], palette[pixel[0]], pixel[2] / 255.0f);
    };
    for (const auto& chunk : chunks_) {
        if (loadCancelled(cancelled)) return {};
        for (const auto& tile : chunk.tiles()) {
            const auto& meta = tile.metadata();
            if (meta.materialTile < 0) continue;
            const int layer = layers.layerForTile[meta.materialTile];
            if (layer < 0) continue;
            const auto [tileMin, tileMax] = surfaceArea(meta, header_.worldScale);
            const glm::vec2 tileSize = tileMax - tileMin;
            if (tileSize.x <= 0.0f || tileSize.y <= 0.0f) continue;
            const auto pixelBoundary = [&](glm::vec2 world) {
                return glm::clamp(glm::ivec2(glm::ceil((world - minimum) / worldPerPixel - 0.5f)),
                    glm::ivec2(0), dims);
            };
            const auto first = pixelBoundary(tileMin);
            const auto end = pixelBoundary(tileMax);
            for (int z = first.y; z < end.y; ++z) {
                for (int x = first.x; x < end.x; ++x) {
                    const glm::vec2 world = minimum + (glm::vec2(x, z) + 0.5f) * worldPerPixel;
                    const glm::vec2 grid = glm::clamp((world - tileMin) / tileSize, 0.0f, 1.0f) *
                        static_cast<float>(kTerrainMaterialResolution) + 0.5f;
                    const glm::ivec2 low(grid);
                    const glm::vec2 fraction = glm::fract(grid);
                    const auto upper = glm::mix(sample(layer, low.x, low.y),
                        sample(layer, low.x + 1, low.y), fraction.x);
                    const auto lower = glm::mix(sample(layer, low.x, low.y + 1),
                        sample(layer, low.x + 1, low.y + 1), fraction.x);
                    const auto material = glm::mix(upper, lower, fraction.y);
                    const auto offset = (static_cast<std::size_t>(z) * map.width + x) * 4;
                    for (int c = 0; c < 3; ++c) {
                        map.pixels[offset + c] = static_cast<std::uint8_t>(
                            std::round(glm::clamp(material[c], 0.0f, 1.0f) * 255.0f));
                    }
                    map.pixels[offset + 3] = 255;
                    if (!map.rockCoverage.empty()) {
                        map.rockCoverage[offset] = static_cast<std::uint8_t>(
                            std::round(glm::clamp(material.w, 0.0f, 1.0f) * 255.0f));
                        map.rockCoverage[offset + 3] = 255;
                    }
                }
            }
        }
    }
    return map;
}

std::size_t TerrainMeshData::selectMaterialTiles(std::span<const int> textureLayers) {
    for (auto& vertex : vertices) {
        const auto sourceTile = static_cast<int>(vertex.terrainMapping.x);
        vertex.terrainMapping.x = sourceTile >= 0 && static_cast<std::size_t>(sourceTile) < textureLayers.size()
            ? static_cast<float>(textureLayers[sourceTile]) : -1.0f;
    }
    auto output = indices.begin();
    std::size_t visibleChunks = 0;
    for (auto& chunk : chunks) {
        auto triangle = indices.begin() + chunk.indexOffset;
        const auto end = triangle + chunk.indexCount;
        chunk.indexOffset = static_cast<std::size_t>(output - indices.begin());
        for (; triangle != end; triangle += 3) {
            // All three vertices of a triangle belong to one tile.
            if (vertices[*triangle].terrainMapping.x < 0.0f) continue;
            if (output != triangle) std::copy_n(triangle, 3, output);
            output += 3;
        }
        chunk.indexCount = static_cast<std::size_t>(output - indices.begin()) - chunk.indexOffset;
        if (chunk.indexCount > 0) ++visibleChunks;
    }
    indices.erase(output, indices.end());
    return visibleChunks;
}

std::size_t TerrainScene::tileCount() const {
    if (meadow_) return 1;
    std::size_t count = 0;
    for (const TerrainChunk& chunk : chunks_) {
        count += chunk.tiles().size();
    }
    return count;
}

std::size_t TerrainScene::waterTileCount() const {
    return waterTiles_.size();
}

namespace {
constexpr float kRoadCellSize = 8.0f;
constexpr float kRoadSegmentCellSize = 16.0f;
constexpr float kRoadSurfaceLift = 0.10f;
// Keep in sync with terrain_road_weights.glsl.
constexpr float kRoadLayoutMaxWidthScale = 1.28f;
constexpr float kRoadLayoutVergePadding = 9.0f;
constexpr float kRoadGpuCellSizeMin = 32.0f;
constexpr int kRoadGpuMaxCellsPerAxis = 256;
constexpr std::uint32_t kRoadGpuHeaderSize = 5;

std::uint32_t roadFloatBits(float value) { return std::bit_cast<std::uint32_t>(value); }

std::pair<int, int> roadCell(glm::vec2 point) {
    const glm::vec2 cell = glm::floor(point / kRoadCellSize);
    return {static_cast<int>(cell.x), static_cast<int>(cell.y)};
}

std::pair<int, int> roadSegmentCell(glm::vec2 point) {
    const glm::vec2 cell = glm::floor(point / kRoadSegmentCellSize);
    return {static_cast<int>(cell.x), static_cast<int>(cell.y)};
}

float roadEdge(glm::vec2 a, glm::vec2 b, glm::vec2 p) {
    const glm::vec2 ab = b - a;
    const glm::vec2 ap = p - a;
    return ab.x * ap.y - ab.y * ap.x;
}

// Keep in sync with roadLayoutHalfWidth() in terrain_road_weights.glsl.
float roadLayoutHalfWidth(float baseHalfWidth, glm::vec2 closest, glm::vec2 outwardDir) {
    const glm::vec2 probe = closest + outwardDir * std::max(1.5f, baseHalfWidth * 0.75f);
    const float swell = std::sin(glm::dot(closest, glm::vec2(0.061f, 0.047f)) + 0.7f) * 0.14f;
    const float meander = std::sin(glm::dot(probe, glm::vec2(0.113f, -0.097f)) + 2.1f) * 0.10f;
    const float pinch = std::sin(glm::dot(probe, glm::vec2(-0.23f, 0.19f)) + 4.3f) * 0.06f;
    const float scale = std::clamp(1.0f + swell + meander + pinch, 0.76f, kRoadLayoutMaxWidthScale);
    return baseHalfWidth * scale;
}
} // namespace

void TerrainScene::setRoadLayout(
    std::vector<TerrainRoadPath> paths, const std::atomic<bool>* cancelled
) {
    roadPaths_ = std::move(paths);
    roadSegments_.clear();
    roadSegmentCells_.clear();
    roadCells_.clear();
    ++roadRevision_;
    const auto indexSegment = [&](std::uint32_t segIndex, glm::vec2 a, glm::vec2 b, float halfWidth) {
        const glm::vec2 pad(halfWidth * kRoadLayoutMaxWidthScale + kRoadLayoutVergePadding);
        const auto [minX, minZ] = roadSegmentCell(glm::min(a, b) - pad);
        const auto [maxX, maxZ] = roadSegmentCell(glm::max(a, b) + pad);
        for (int z = minZ; z <= maxZ; ++z) {
            for (int x = minX; x <= maxX; ++x) roadSegmentCells_[{x, z}].push_back(segIndex);
        }
    };
    for (std::uint32_t pathId = 0; pathId < roadPaths_.size(); ++pathId) {
        if (loadCancelled(cancelled)) {
            roadPaths_.clear();
            roadSegments_.clear();
            roadSegmentCells_.clear();
            return;
        }
        const auto& path = roadPaths_[pathId];
        if (path.points.size() < 2) continue;
        const float halfWidth = path.width * 0.5f;
        for (std::size_t i = 1; i < path.points.size(); ++i) {
            const glm::vec2 a = path.points[i - 1];
            const glm::vec2 b = path.points[i];
            if (glm::dot(b - a, b - a) <= 1e-6f) continue;
            const auto pad = glm::vec2(halfWidth * kRoadLayoutMaxWidthScale);
            if (glm::any(glm::lessThan(glm::max(a, b) + pad, glm::vec2(boundsMinimum_.x, boundsMinimum_.z))) ||
                glm::any(glm::greaterThan(glm::min(a, b) - pad, glm::vec2(boundsMaximum_.x, boundsMaximum_.z)))) continue;
            const auto segIndex = static_cast<std::uint32_t>(roadSegments_.size());
            roadSegments_.push_back({a, b, halfWidth, pathId});
            indexSegment(segIndex, a, b, halfWidth);
        }
    }
}

TerrainMeshData TerrainScene::buildRoadMesh(
    std::vector<TerrainRoadPath> paths, const std::atomic<bool>* cancelled
) {
    setRoadLayout(std::move(paths), cancelled);
    TerrainMeshData mesh;
    const auto indexTriangle = [&](const RoadTriangle& triangle) {
        const auto [minX, minZ] = roadCell(glm::min(glm::min(triangle[0], triangle[1]), triangle[2]));
        const auto [maxX, maxZ] = roadCell(glm::max(glm::max(triangle[0], triangle[1]), triangle[2]));
        for (int z = minZ; z <= maxZ; ++z) {
            for (int x = minX; x <= maxX; ++x) roadCells_[{x, z}].push_back(triangle);
        }
    };
    for (const auto& path : roadPaths_) {
        if (path.points.size() < 2) continue;
        const float halfWidth = path.width * 0.5f;
        const int columns = std::max(2, static_cast<int>(std::ceil(path.width / kTerrainRoadSampleSpacing)));
        const std::size_t last = path.points.size() - 1;
        const bool closed = last > 2 && path.points.front() == path.points.back();
        const auto sideDirAt = [&](std::size_t i) {
            const auto previous = i == 0 ? (closed ? last - 1 : 0) : i - 1;
            const auto next = i == last ? (closed ? 1 : last) : i + 1;
            const glm::vec2 before = i == previous ? path.points[next] - path.points[i]
                : path.points[i] - path.points[previous];
            const glm::vec2 after = i == next ? before : path.points[next] - path.points[i];
            const glm::vec2 incoming = glm::normalize(before);
            const glm::vec2 outgoing = glm::normalize(after);
            const glm::vec2 sum = incoming + outgoing;
            const glm::vec2 tangent = glm::dot(sum, sum) > 0.001f ? glm::normalize(sum) : outgoing;
            return glm::vec2(-tangent.y, tangent.x) / std::max(0.65f, glm::dot(tangent, outgoing));
        };
        std::optional<std::uint32_t> lastRow;
        glm::vec2 lastLeft{}, lastRight{};
        const auto appendRow = [&](glm::vec2 center, glm::vec2 sideDir, float distance) {
            const float unitLen = glm::length(sideDir);
            const glm::vec2 unitDir = unitLen > 1e-5f ? sideDir / unitLen : glm::vec2(1.0f, 0.0f);
            const float leftHalf = roadLayoutHalfWidth(halfWidth, center, -unitDir);
            const float rightHalf = roadLayoutHalfWidth(halfWidth, center, unitDir);
            const glm::vec2 left = center - sideDir * leftHalf;
            const glm::vec2 right = center + sideDir * rightHalf;
            const auto row = static_cast<std::uint32_t>(mesh.vertices.size());
            for (int column = 0; column <= columns; ++column) {
                const float u = static_cast<float>(column) / columns;
                const glm::vec2 p = glm::mix(left, right, u);
                const auto y = renderedHeightAtWorld(p);
                if (!y) {
                    mesh.vertices.resize(row);
                    lastRow.reset();
                    return;
                }
                constexpr float probe = 0.35f;
                const glm::vec2 dx(probe, 0.0f), dz(0.0f, probe);
                const glm::vec3 normal = glm::normalize(glm::vec3(
                    renderedHeightAtWorld(p - dx).value_or(*y) - renderedHeightAtWorld(p + dx).value_or(*y),
                    2.0f * probe,
                    renderedHeightAtWorld(p - dz).value_or(*y) - renderedHeightAtWorld(p + dz).value_or(*y)));
                // Slightly darker, irregular shoulders. Colors are interpolated on the mesh.
                const float edge = std::abs(2.0f * u - 1.0f);
                const float grain = std::sin(distance * 1.9f + u * 17.0f) *
                    std::sin(distance * 0.77f - u * 11.0f);
                const float tone = 1.0f - 0.22f * glm::smoothstep(0.65f, 1.0f, edge) + 0.09f * grain;
                mesh.vertices.push_back({
                    {p.x, *y + kRoadSurfaceLift, p.y}, normal, {u, distance},
                    glm::vec4(glm::vec3(0.155f, 0.103f, 0.055f) * tone, 1.0f)
                });
            }
            if (lastRow) {
                for (int column = 0; column < columns; ++column) {
                    const auto a = *lastRow + static_cast<std::uint32_t>(column);
                    const auto b = row + static_cast<std::uint32_t>(column);
                    mesh.indices.insert(mesh.indices.end(), {a, a + 1u, b, b, a + 1u, b + 1u});
                }
                indexTriangle({lastLeft, lastRight, left});
                indexTriangle({left, lastRight, right});
            }
            lastRow = row;
            lastLeft = left;
            lastRight = right;
        };

        float distance = 0.0f;
        appendRow(path.points.front(), sideDirAt(0), distance);
        for (std::size_t i = 1; i < path.points.size(); ++i) {
            if (loadCancelled(cancelled)) {
                roadPaths_.clear();
                roadSegments_.clear();
                roadSegmentCells_.clear();
                roadCells_.clear();
                return {};
            }
            const glm::vec2 start = path.points[i - 1], end = path.points[i];
            const glm::vec2 startDir = sideDirAt(i - 1), endDir = sideDirAt(i);
            const float length = glm::length(end - start);
            const int intervals = static_cast<int>(std::ceil(length / kTerrainRoadSampleSpacing));
            for (int step = 1; step <= intervals; ++step) {
                const float t = static_cast<float>(step) / intervals;
                appendRow(glm::mix(start, end, t), glm::mix(startDir, endDir, t), distance + t * length);
            }
            distance += length;
        }
    }
    return mesh;
}

TerrainRoadInfo TerrainScene::roadInfoAtWorld(glm::vec2 worldPosition) const {
    TerrainRoadInfo best;
    if (roadSegmentCells_.empty()) return best;
    const auto found = roadSegmentCells_.find(roadSegmentCell(worldPosition));
    if (found == roadSegmentCells_.end()) return best;
    for (const std::uint32_t segIndex : found->second) {
        const auto& seg = roadSegments_[segIndex];
        const glm::vec2 span = seg.b - seg.a;
        const float spanLenSq = glm::dot(span, span);
        if (spanLenSq <= 1e-6f) continue;
        const float t = std::clamp(glm::dot(worldPosition - seg.a, span) / spanLenSq, 0.0f, 1.0f);
        const glm::vec2 closest = seg.a + t * span;
        const glm::vec2 offset = worldPosition - closest;
        const float dist = glm::length(offset);
        const glm::vec2 tangent = span / std::sqrt(spanLenSq);
        const glm::vec2 rightDir(-tangent.y, tangent.x);
        const float signedSide = glm::dot(offset, rightDir) >= 0.0f ? 1.0f : -1.0f;
        const glm::vec2 outwardDir = dist > 1e-4f ? offset / dist : rightDir * signedSide;
        const float localHalf = roadLayoutHalfWidth(seg.halfWidth, closest, outwardDir);
        const float edgeDist = dist - localHalf;
        if (!best.valid || edgeDist < best.edgeDistance) {
            best.distance = dist;
            best.halfWidth = localHalf;
            best.normalized = localHalf > 1e-4f ? dist / localHalf : 100.0f;
            best.edgeDistance = edgeDist;
            best.side = signedSide;
            best.valid = true;
        }
    }
    return best;
}

bool TerrainScene::roadContains(glm::vec2 worldPosition) const {
    if (!roadSegmentCells_.empty()) {
        return roadInfoAtWorld(worldPosition).edgeDistance <= 0.0f;
    }
    if (roadCells_.empty()) return false;
    const auto found = roadCells_.find(roadCell(worldPosition));
    if (found == roadCells_.end()) return false;
    for (const auto& triangle : found->second) {
        const float a = roadEdge(triangle[0], triangle[1], worldPosition);
        const float b = roadEdge(triangle[1], triangle[2], worldPosition);
        const float c = roadEdge(triangle[2], triangle[0], worldPosition);
        if ((a >= 0.0f && b >= 0.0f && c >= 0.0f) || (a <= 0.0f && b <= 0.0f && c <= 0.0f)) return true;
    }
    return false;
}

std::vector<std::uint32_t> TerrainScene::buildRoadGpuIndex(bool paintedTrails) const {
    if (roadSegments_.empty()) return std::vector<std::uint32_t>(kRoadGpuHeaderSize, 0);
    // paintedLand() finishes blending at 1.35 m from the perturbed edge.
    // Leave a margin for FP rounding and keep the full verge for other styles.
    const float verge = paintedTrails ? 1.5f : kRoadLayoutVergePadding;
    const float minimumCell = paintedTrails ? 3.f : kRoadGpuCellSizeMin;
    const int maxCells = paintedTrails ? 512 : kRoadGpuMaxCellsPerAxis;
    glm::vec2 minimum(1e9f);
    glm::vec2 maximum(-1e9f);
    for (const auto& seg : roadSegments_) {
        const glm::vec2 pad(seg.halfWidth * kRoadLayoutMaxWidthScale + verge);
        minimum = glm::min(minimum, glm::min(seg.a, seg.b) - pad);
        maximum = glm::max(maximum, glm::max(seg.a, seg.b) + pad);
    }
    const glm::vec2 extent = glm::max(maximum - minimum, glm::vec2(1.0f));
    const float cellSize = std::max(minimumCell,
        std::max(extent.x, extent.y) / static_cast<float>(maxCells));
    const glm::ivec2 dimensions = glm::clamp(glm::ivec2(glm::ceil(extent / cellSize)),
        glm::ivec2(1), glm::ivec2(maxCells));
    const auto cellAt = [&](glm::vec2 point) {
        return glm::clamp(glm::ivec2(glm::floor((point - minimum) / cellSize)),
            glm::ivec2(0), dimensions - 1);
    };
    const auto cellCount = static_cast<std::size_t>(dimensions.x * dimensions.y);
    std::vector<std::vector<std::uint32_t>> cells(cellCount);
    std::vector<std::uint32_t> data(kRoadGpuHeaderSize + cellCount * 2);
    data[0] = static_cast<std::uint32_t>(dimensions.x);
    data[1] = static_cast<std::uint32_t>(dimensions.y);
    data[2] = roadFloatBits(minimum.x);
    data[3] = roadFloatBits(minimum.y);
    data[4] = roadFloatBits(cellSize);
    for (const auto& seg : roadSegments_) {
        const glm::vec2 pad(seg.halfWidth * kRoadLayoutMaxWidthScale + verge);
        const auto start = cellAt(glm::min(seg.a, seg.b) - pad);
        const auto end = cellAt(glm::max(seg.a, seg.b) + pad);
        const auto offset = static_cast<std::uint32_t>(data.size());
        data.insert(data.end(), {
            roadFloatBits(seg.a.x), roadFloatBits(seg.a.y),
            roadFloatBits(seg.b.x), roadFloatBits(seg.b.y),
            roadFloatBits(seg.halfWidth), 10u, seg.pathId
        });
        for (int z = start.y; z <= end.y; ++z) {
            for (int x = start.x; x <= end.x; ++x) cells[static_cast<std::size_t>(z * dimensions.x + x)].push_back(offset);
        }
    }
    for (std::size_t i = 0; i < cells.size(); ++i) {
        data[kRoadGpuHeaderSize + i * 2] = static_cast<std::uint32_t>(data.size());
        data[kRoadGpuHeaderSize + i * 2 + 1] = static_cast<std::uint32_t>(cells[i].size());
        data.insert(data.end(), cells[i].begin(), cells[i].end());
    }
    return data;
}

TerrainGrassSurface TerrainScene::bakeGrassSurface(const std::atomic<bool>* cancelled) const {
    if (grassTiles_.empty() || loadCancelled(cancelled)) return {};

    constexpr float targetTexelSize = 4.0f;
    constexpr int maxResolution = 2048;
    const glm::vec2 minimum(boundsMinimum_.x, boundsMinimum_.z);
    const glm::vec2 extent = glm::max(glm::vec2(boundsMaximum_.x, boundsMaximum_.z) - minimum,
        glm::vec2(0.0001f));
    const float texelSize = std::max(targetTexelSize, std::max(extent.x, extent.y) / maxResolution);
    const glm::ivec2 dims = glm::clamp(glm::ivec2(glm::ceil(extent / texelSize)),
        glm::ivec2(2), glm::ivec2(maxResolution));
    const glm::vec2 worldPerPixel = extent / glm::vec2(dims);
    const auto pixelBoundary = [&](glm::vec2 world) {
        return glm::clamp(glm::ivec2(glm::ceil((world - minimum) / worldPerPixel - 0.5f)),
            glm::ivec2(0), dims);
    };
    const auto encode = [](float value) {
        return static_cast<std::uint8_t>(std::round(glm::clamp(value, 0.0f, 1.0f) * 255.0f));
    };

    TerrainGrassSurface surface;
    surface.width = dims.x;
    surface.height = dims.y;
    surface.pixels.resize(static_cast<std::size_t>(surface.width) * surface.height * 4);
    for (const auto& tile : grassTiles_) {
        const auto first = pixelBoundary(tile.minimum);
        const auto end = pixelBoundary(tile.maximum);
        for (int z = first.y; z < end.y; ++z) {
            if (loadCancelled(cancelled)) return {};
            for (int x = first.x; x < end.x; ++x) {
                const glm::vec2 world = minimum + (glm::vec2(x, z) + 0.5f) * worldPerPixel;
                const auto sample = grassAtWorld(world);
                if (!sample || sample->height <= 0.0f) continue;
                if (const auto water = waterHeightAtWorld(world)) {
                    const auto ground = renderedHeightAtWorld(world);
                    if (!ground || *water > *ground + 0.02f) continue;
                }
                const float coverage = glm::smoothstep(0.008f, 0.32f, sample->height);
                const auto offset = (static_cast<std::size_t>(z) * surface.width + x) * 4;
                for (int c = 0; c < 3; ++c) {
                    const float linear = sample->color[c] * coverage;
                    const float srgb = linear <= 0.0031308f ? 12.92f * linear
                        : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
                    surface.pixels[offset + c] = encode(srgb);
                }
                surface.pixels[offset + 3] = encode(coverage);
            }
        }
    }
    return surface;
}

std::optional<GrassSample> TerrainScene::grassAtWorld(const glm::vec2& worldPosition) const {
    if (meadow_) {
        if (!renderedHeightAtWorld(worldPosition)) return std::nullopt;
        const auto tint = meadow_->grass(worldPosition);
        return GrassSample{tint.x / 255.0f,
            {kGrassSrgbToLinear[tint.y], kGrassSrgbToLinear[tint.z], kGrassSrgbToLinear[tint.w]}};
    }
    if (grassTiles_.empty()) return std::nullopt;
    const auto candidates = grassTilesByCell_.find(surfaceCell(worldPosition));
    if (candidates == grassTilesByCell_.end()) return std::nullopt;

    const GrassTile* selected = nullptr;
    for (const std::size_t index : candidates->second) {
        const GrassTile& tile = grassTiles_[index];
        if (containsPoint(worldPosition, tile.minimum, tile.maximum) &&
            (selected == nullptr || tile.lod > selected->lod)) {
            selected = &tile;
        }
    }
    if (selected == nullptr) return std::nullopt;

    constexpr int last = kTerrainGrassResolution - 1;
    const glm::vec2 position = glm::clamp(
        (worldPosition - selected->minimum) / (selected->maximum - selected->minimum),
        glm::vec2(0.0f), glm::vec2(1.0f)
    ) * static_cast<float>(last);
    const glm::ivec2 a(glm::floor(position));
    const glm::ivec2 b = glm::min(a + 1, glm::ivec2(last));
    const glm::vec2 weight = glm::fract(position);
    const auto sample = [&](int x, int z) {
        const std::size_t offset = (z * kTerrainGrassResolution + x) * 4u;
        const auto* bytes = selected->bytes.data() + offset;
        const float height = static_cast<float>(bytes[0]) / 255.0f;
        const glm::vec3 color(kGrassSrgbToLinear[bytes[1]], kGrassSrgbToLinear[bytes[2]],
            kGrassSrgbToLinear[bytes[3]]);
        return glm::vec4(color * height, height);
    };
    const glm::vec4 data = glm::mix(
        glm::mix(sample(a.x, a.y), sample(b.x, a.y), weight.x),
        glm::mix(sample(a.x, b.y), sample(b.x, b.y), weight.x),
        weight.y
    );
    // Color in empty texels must not bleed into nearby planted areas.
    return GrassSample{data.w, data.w > 0.0f ? glm::vec3(data) / data.w : glm::vec3(0.0f)};
}

std::optional<float> TerrainScene::waterHeightAtWorld(const glm::vec2& worldPosition) const {
    if (waterTiles_.empty()) return std::nullopt;
    const auto candidates = waterTilesByCell_.find(surfaceCell(worldPosition));
    if (candidates == waterTilesByCell_.end()) return std::nullopt;

    const WaterTileData* selected = nullptr;
    glm::vec2 grid(0.0f);
    constexpr int last = kTerrainWaterResolution - 1;
    for (const std::size_t index : candidates->second) {
        const auto& tile = waterTiles_[index];
        const auto [minimum, maximum] = surfaceArea(tile.metadata, header_.worldScale);
        if (containsPoint(worldPosition, minimum, maximum) &&
            (selected == nullptr || tile.metadata.lod > selected->metadata.lod)) {
            selected = &tile;
            grid = (worldPosition - minimum) / (maximum - minimum) * static_cast<float>(last);
        }
    }
    if (selected == nullptr) return std::nullopt;

    const glm::ivec2 corner = glm::clamp(glm::ivec2(glm::floor(grid)), glm::ivec2(0), glm::ivec2(last - 1));
    const std::size_t i = corner.y * kTerrainWaterResolution + corner.x;
    const auto& heights = selected->samples;
    const float h00 = heights[i].height;
    const float h10 = heights[i + 1].height;
    const float h01 = heights[i + kTerrainWaterResolution].height;
    const float h11 = heights[i + kTerrainWaterResolution + 1].height;
    // Match the rendered water mesh, which drops quads at invalid samples.
    if (std::min({h00, h10, h01, h11}) <= 1.0f) return std::nullopt;
    const glm::vec2 w = grid - glm::vec2(corner);
    const float height = w.x + w.y <= 1.0f
        ? h00 + (h10 - h00) * w.x + (h01 - h00) * w.y
        : h11 + (h01 - h11) * (1.0f - w.x) + (h10 - h11) * (1.0f - w.y);
    return height / 65535.0f * header_.maximumHeight;
}

std::optional<float> TerrainScene::heightAtWorld(const glm::vec2& worldPosition) const {
    if (meadow_) return renderedHeightAtWorld(worldPosition);
    const TerrainTile* selectedTile = nullptr;
    for (const TerrainChunk& chunk : chunks_) {
        for (const TerrainTile& tile : chunk.tiles()) {
            if (!tile.containsWorldPoint(worldPosition)) {
                continue;
            }
            if (selectedTile == nullptr || tile.metadata().lod > selectedTile->metadata().lod) {
                selectedTile = &tile;
            }
        }
    }
    return selectedTile == nullptr
        ? std::nullopt
        : selectedTile->heightAtWorld(
            worldPosition,
            header_.worldScale,
            header_.maximumHeight
        );
}

const TerrainTile* TerrainScene::renderedTileAtWorld(glm::vec2 worldPosition) const {
    const TerrainTile* selectedTile = nullptr;
    for (const TerrainChunk& chunk : chunks_) {
        const auto& min = chunk.boundsMinimum();
        const auto& max = chunk.boundsMaximum();
        if (!containsPoint(worldPosition, {min.x, min.z}, {max.x, max.z})) continue;
        for (const TerrainTile& tile : chunk.tiles()) {
            if (!tile.containsWorldPoint(worldPosition)) {
                continue;
            }
            if (selectedTile == nullptr ||
                tile.metadata().lod > selectedTile->metadata().lod) {
                selectedTile = &tile;
            }
        }
    }
    return selectedTile;
}

std::optional<glm::vec3> TerrainScene::materialWeightsAtWorld(
    glm::vec2 worldPosition, const std::array<glm::vec3, 256>& weights) const {
    const auto* tile = renderedTileAtWorld(worldPosition);
    if (!tile || tile->metadata().materialTile < 0) return std::nullopt;
    const auto& samples = materialTiles_[tile->metadata().materialTile];
    const auto [minimum, maximum] = surfaceArea(tile->metadata(), header_.worldScale);
    constexpr int size = kTerrainMaterialResolution;
    const glm::vec2 grid = glm::clamp((worldPosition - minimum) / (maximum - minimum) *
        static_cast<float>(size) - 0.5f, 0.0f, static_cast<float>(size - 1));
    const glm::ivec2 low(grid);
    const glm::ivec2 high = glm::min(low + 1, glm::ivec2(size - 1));
    const glm::vec2 fraction = glm::fract(grid);
    const auto sample = [&](int x, int z) {
        const auto& material = samples[z * size + x];
        return glm::mix(weights[material.secondId], weights[material.firstId], material.firstWeight / 255.0f);
    };
    return glm::mix(glm::mix(sample(low.x, low.y), sample(high.x, low.y), fraction.x),
        glm::mix(sample(low.x, high.y), sample(high.x, high.y), fraction.x), fraction.y);
}

std::optional<float> TerrainScene::renderedHeightAtWorld(const glm::vec2& worldPosition) const {
    if (meadow_) return meadowSurface(worldPosition, meadowHeights_);
    const auto* selectedTile = renderedTileAtWorld(worldPosition);
    return selectedTile == nullptr
        ? std::nullopt
        : selectedTile->renderedHeightAtWorld(
            worldPosition,
            header_.worldScale,
            header_.maximumHeight,
            kTerrainRenderSampleStride
        );
}

glm::vec3 TerrainScene::centerPosition() const {
    const glm::vec2 terrainCenter(
        (boundsMinimum_.x + boundsMaximum_.x) * 0.5f,
        (boundsMinimum_.z + boundsMaximum_.z) * 0.5f
    );

    // MainField's geometric midpoint is the shared corner of four tiles. A
    // player spawned exactly on that corner sees the independent source
    // height samples as a hard cross-shaped seam. Pick the center of the
    // nearest central tile instead, which remains at the middle of MainField
    // while giving the player a continuous local ground surface.
    const TerrainTile* centralTile = nullptr;
    glm::vec3 centralTileCenter(0.0f);
    float bestDistance = std::numeric_limits<float>::max();
    for (const TerrainChunk& chunk : chunks_) {
        for (const TerrainTile& tile : chunk.tiles()) {
            const glm::vec3 tileCenter =
                (tile.boundsMinimum() + tile.boundsMaximum()) * 0.5f;
            const float distance = glm::distance(
                glm::vec2(tileCenter.x, tileCenter.z),
                terrainCenter
            );
            const bool preferredTie = centralTile != nullptr &&
                std::abs(distance - bestDistance) < 0.0001f &&
                (tileCenter.x > centralTileCenter.x ||
                 (tileCenter.x == centralTileCenter.x && tileCenter.z > centralTileCenter.z));
            if (centralTile == nullptr || distance < bestDistance || preferredTie) {
                centralTile = &tile;
                centralTileCenter = tileCenter;
                bestDistance = distance;
            }
        }
    }
    if (centralTile != nullptr) {
        const std::optional<float> height = centralTile->heightAtWorld(
            glm::vec2(centralTileCenter.x, centralTileCenter.z),
            header_.worldScale,
            header_.maximumHeight
        );
        return glm::vec3(
            centralTileCenter.x,
            height.value_or(centralTileCenter.y),
            centralTileCenter.z
        );
    }

    const std::optional<float> height = heightAtWorld(terrainCenter);
    return glm::vec3(terrainCenter.x, height.value_or(boundsMinimum_.y), terrainCenter.y);
}

TerrainMeshData TerrainScene::buildMesh(const TerrainMeshOptions& options,
                                        const std::atomic<bool>* cancelled) const {
    TerrainMeshData mesh;
    if (meadow_) return meadowDisc(*meadow_, meadowHeights_, cancelled);
    std::vector<std::size_t> chunkVertexOffsets;
    chunkVertexOffsets.reserve(chunks_.size() + 1);
    for (const TerrainChunk& chunk : chunks_) {
        if (loadCancelled(cancelled)) return {};
        chunkVertexOffsets.push_back(mesh.vertices.size());
        chunk.appendMesh(
            options.sampleStride,
            header_.worldScale,
            header_.maximumHeight,
            mesh
        );
    }
    chunkVertexOffsets.push_back(mesh.vertices.size());
    stitchTerrainMesh(mesh, cancelled);
    if (loadCancelled(cancelled)) return {};

    // All chunks address the same macro texture in terrain space.
    const glm::vec2 minimum(boundsMinimum_.x, boundsMinimum_.z);
    const glm::vec2 extent = glm::max(
        glm::vec2(boundsMaximum_.x, boundsMaximum_.z) - minimum, glm::vec2(0.0001f)
    );
    for (std::size_t chunkIndex = 0; chunkIndex < mesh.chunks.size(); ++chunkIndex) {
        TerrainChunkMesh& chunk = mesh.chunks[chunkIndex];
        for (std::size_t i = chunkVertexOffsets[chunkIndex];
             i < chunkVertexOffsets[chunkIndex + 1]; ++i) {
            Vertex& vertex = mesh.vertices[i];
            const glm::vec2 uv = (glm::vec2(vertex.position.x, vertex.position.z) - minimum) / extent;
            vertex.terrainMapping.z = uv.x;
            vertex.terrainMapping.w = uv.y;
            // Stitching can move a seam vertex outside this chunk's original height range.
            chunk.boundsMinimum.y = std::min(chunk.boundsMinimum.y, vertex.position.y);
            chunk.boundsMaximum.y = std::max(chunk.boundsMaximum.y, vertex.position.y);
        }
    }
    return mesh;
}

TerrainMeshData TerrainScene::buildWaterMesh(const WaterMeshOptions& options,
                                             const std::atomic<bool>* cancelled) const {
    TerrainMeshData mesh;
    const std::uint32_t sampleStride = std::clamp(
        options.sampleStride,
        1u,
        kTerrainWaterResolution - 1
    );
    std::vector<std::uint32_t> sampleCoordinates;
    for (std::uint32_t sampleCoordinate = 0;
         sampleCoordinate < kTerrainWaterResolution - 1;
         sampleCoordinate += sampleStride) {
        sampleCoordinates.push_back(sampleCoordinate);
    }
    if (sampleCoordinates.empty() ||
        sampleCoordinates.back() != kTerrainWaterResolution - 1) {
        sampleCoordinates.push_back(kTerrainWaterResolution - 1);
    }

    const auto sampleAt = [](const WaterTileData& tile, std::uint32_t x, std::uint32_t z) {
        return tile.samples[
            static_cast<std::size_t>(z) * kTerrainWaterResolution + x
        ];
    };
    const auto validSample = [](WaterSample sample) {
        // BOTW stores 0/1 for cells without a water surface.
        return sample.height > 1;
    };
    const auto worldPosition = [this, &sampleAt](
        const WaterTileData& tile,
        std::uint32_t x,
        std::uint32_t z
    ) {
        const float worldExtent = header_.worldScale * kTerrainWorldExtentMultiplier;
        const glm::vec2 worldCenter =
            tile.metadata.gridPosition / kTerrainGridSize * worldExtent;
        const float worldSize =
            tile.metadata.areaSize / kTerrainGridSize * worldExtent;
        const float normalizedX = static_cast<float>(x) /
            static_cast<float>(kTerrainWaterResolution - 1);
        const float normalizedZ = static_cast<float>(z) /
            static_cast<float>(kTerrainWaterResolution - 1);
        const WaterSample sample = sampleAt(tile, x, z);
        return glm::vec3(
            worldCenter.x + (normalizedX - 0.5f) * worldSize,
            static_cast<float>(sample.height) / 65535.0f * header_.maximumHeight,
            worldCenter.y + (normalizedZ - 0.5f) * worldSize
        );
    };

    for (const WaterTileData& tile : waterTiles_) {
        if (loadCancelled(cancelled)) return {};
        const std::uint32_t rowSize = static_cast<std::uint32_t>(
            sampleCoordinates.size()
        );
        std::vector<std::int32_t> vertexMap(
            static_cast<std::size_t>(kTerrainWaterResolution) *
                kTerrainWaterResolution,
            -1
        );
        TerrainChunkMesh chunk;
        chunk.lod = tile.metadata.lod;
        chunk.coordinate = glm::ivec2(
            static_cast<int>(std::lround(tile.metadata.gridPosition.x)),
            static_cast<int>(std::lround(tile.metadata.gridPosition.y))
        );
        chunk.tileCount = 1;
        chunk.indexOffset = mesh.indices.size();
        chunk.boundsMinimum = glm::vec3(std::numeric_limits<float>::max());
        chunk.boundsMaximum = glm::vec3(std::numeric_limits<float>::lowest());

        const auto ensureVertex = [&](std::uint32_t x, std::uint32_t z) {
            const std::size_t mapIndex =
                static_cast<std::size_t>(z) * kTerrainWaterResolution + x;
            if (vertexMap[mapIndex] >= 0) {
                return static_cast<std::uint32_t>(vertexMap[mapIndex]);
            }

            const glm::vec3 current = worldPosition(tile, x, z);
            const std::uint32_t leftX = x == 0 ? 0 : x - 1;
            const std::uint32_t rightX = x + 1 >= kTerrainWaterResolution
                ? kTerrainWaterResolution - 1
                : x + 1;
            const std::uint32_t downZ = z == 0 ? 0 : z - 1;
            const std::uint32_t upZ = z + 1 >= kTerrainWaterResolution
                ? kTerrainWaterResolution - 1
                : z + 1;
            glm::vec3 normal = glm::cross(
                worldPosition(tile, x, upZ) - worldPosition(tile, x, downZ),
                worldPosition(tile, rightX, z) - worldPosition(tile, leftX, z)
            );
            if (glm::length(normal) <= std::numeric_limits<float>::epsilon()) {
                normal = glm::vec3(0.0f, 1.0f, 0.0f);
            } else {
                normal = glm::normalize(normal);
            }

            const WaterSample sample = sampleAt(tile, x, z);
            const glm::vec2 flow(
                (static_cast<float>(sample.flowX) - 32768.0f) / 32768.0f,
                (static_cast<float>(sample.flowZ) - 32768.0f) / 32768.0f
            );
            const glm::vec4 vertexData(
                glm::clamp(flow.x * 0.5f + 0.5f, 0.0f, 1.0f),
                glm::clamp(flow.y * 0.5f + 0.5f, 0.0f, 1.0f),
                static_cast<float>(sample.material) / 7.0f,
                0.5f
            );
            vertexMap[mapIndex] = static_cast<std::int32_t>(mesh.vertices.size());
            mesh.vertices.push_back({
                current,
                normal,
                glm::vec2(
                    static_cast<float>(x) /
                        static_cast<float>(kTerrainWaterResolution - 1),
                    static_cast<float>(z) /
                        static_cast<float>(kTerrainWaterResolution - 1)
                ),
                vertexData
            });
            chunk.boundsMinimum = glm::min(chunk.boundsMinimum, current);
            chunk.boundsMaximum = glm::max(chunk.boundsMaximum, current);
            return static_cast<std::uint32_t>(vertexMap[mapIndex]);
        };

        for (std::uint32_t z = 0; z + 1 < rowSize; ++z) {
            for (std::uint32_t x = 0; x + 1 < rowSize; ++x) {
                const std::uint32_t x0 = sampleCoordinates[x];
                const std::uint32_t x1 = sampleCoordinates[x + 1];
                const std::uint32_t z0 = sampleCoordinates[z];
                const std::uint32_t z1 = sampleCoordinates[z + 1];
                if (!validSample(sampleAt(tile, x0, z0)) ||
                    !validSample(sampleAt(tile, x1, z0)) ||
                    !validSample(sampleAt(tile, x0, z1)) ||
                    !validSample(sampleAt(tile, x1, z1))) {
                    continue;
                }
                const std::uint32_t first = ensureVertex(x0, z0);
                const std::uint32_t second = ensureVertex(x0, z1);
                const std::uint32_t third = ensureVertex(x1, z0);
                const std::uint32_t fourth = ensureVertex(x1, z1);
                mesh.indices.insert(mesh.indices.end(), {
                    first, second, third,
                    second, fourth, third
                });
            }
        }

        chunk.indexCount = mesh.indices.size() - chunk.indexOffset;
        if (chunk.indexCount > 0) {
            mesh.chunks.push_back(chunk);
        }
    }

    if (!mesh.indices.empty()) {
        stitchTerrainMesh(mesh, cancelled);
        if (loadCancelled(cancelled)) return {};
    }
    return mesh;
}

} // namespace VulkCore
