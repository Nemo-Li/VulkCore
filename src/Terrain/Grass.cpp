#include "vulkcore/Terrain/Grass.hpp"

#include "vulkcore/Terrain/Meadow.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace VulkCore {
namespace {

struct GrassLodSettings {
    float cellSize;
    int samplesPerSide;
    glm::vec4 fade; // Fade-in start/end and fade-out start/end, in terrain units.
};

constexpr GrassLodSettings kNearMeshSettings{8.0f, 20, {0.0f, 0.0f, 30.0f, 40.0f}};
constexpr GrassLodSettings kCrossCardSettings{16.0f, 40,
    {kNearMeshSettings.fade.z, kNearMeshSettings.fade.w, 65.0f, 96.0f}};
constexpr GrassLodSettings kFlowerSettings{8.0f, 8, {0.0f, 0.0f, 19.0f, 27.0f}};
constexpr GrassLodSettings kDetailSettings{8.0f, 8, {0.0f, 0.0f, 30.0f, 46.0f}};
// A view-dependent decoration only. The same cell cache follows the camera
// across tile boundaries, independently of the physical forest and its LODs.
constexpr GrassLodSettings kWoodSettings{120.0f, 15, {120.0f, 215.0f, 910.0f, 1280.0f}};
constexpr float kMappedGrassHeight = kDefaultGrassHeight * 1.18f;
constexpr float kAnchorSize = 4.0f;
constexpr float kAnchorPadding = 3.0f; // Half the anchor cell's diagonal, rounded up.
constexpr float kPi = 3.14159265358979323846f;
constexpr float kGoldenAngle = 2.39996323f;

const GrassLodSettings& settings(GrassLod lod) {
    if (lod == GrassLod::NearMesh) return kNearMeshSettings;
    if (lod == GrassLod::CrossCard) return kCrossCardSettings;
    if (lod == GrassLod::TerrainDetail) return kDetailSettings;
    if (lod == GrassLod::DistantWoods) return kWoodSettings;
    return kFlowerSettings;
}

std::uint32_t hashBits(std::uint32_t value) {
    value ^= value >> 16u;
    value *= 0x7FEB352Du;
    value ^= value >> 15u;
    value *= 0x846CA68Bu;
    return value ^ (value >> 16u);
}

float hash01(std::uint32_t value) {
    return static_cast<float>(hashBits(value) & 0x00FFFFFFu) / 16777216.0f;
}

std::uint32_t cellSeed(int x, int z, GrassLod lod) {
    return hashBits(0xB07F123u ^ (static_cast<std::uint32_t>(lod) * 0x94D049BBu) ^
        hashBits(static_cast<std::uint32_t>(x) * 0x9E3779B9u) ^
        hashBits(static_cast<std::uint32_t>(z) * 0x85EBCA6Bu));
}

float gridHash01(int x, int z, std::uint32_t salt) {
    return hash01(salt ^ hashBits(static_cast<std::uint32_t>(x) * 0x9E3779B9u) ^
        hashBits(static_cast<std::uint32_t>(z) * 0x85EBCA6Bu));
}

float smoothNoise2D(glm::vec2 point, std::uint32_t salt) {
    const glm::vec2 cell = glm::floor(point);
    const glm::vec2 f = point - cell;
    const glm::vec2 t = f * f * (3.0f - 2.0f * f);
    const int ix = static_cast<int>(cell.x);
    const int iz = static_cast<int>(cell.y);
    const float a = gridHash01(ix, iz, salt);
    const float b = gridHash01(ix + 1, iz, salt);
    const float c = gridHash01(ix, iz + 1, salt);
    const float d = gridHash01(ix + 1, iz + 1, salt);
    return std::lerp(std::lerp(a, b, t.x), std::lerp(c, d, t.x), t.y);
}

bool intersectsDisk(glm::vec2 origin, glm::vec2 minimum, glm::vec2 maximum, float radius) {
    const glm::vec2 nearest = glm::clamp(origin, minimum, maximum) - origin;
    return glm::dot(nearest, nearest) <= radius * radius;
}

struct RoadGrassTransition {
    float density = 1.0f;
    float heightScale = 1.0f;
    float verge = 0.0f; // 1 = inside/right at dirt road edge, 0 = full meadow
    bool nearRoad = false;
};

RoadGrassTransition evaluateRoadGrassTransition(const TerrainScene& terrain, glm::vec2 point, bool meadow = false) {
    const TerrainRoadInfo info = terrain.roadInfoAtWorld(point);
    if (!info.valid) return {};
    if (meadow) {
        // Inverse of Meadow::trailEdge, also used by paintedLand. Keep the
        // worn strip clear and bring blades back gradually on either side.
        if (info.edgeDistance >= 1.35f) return {};
        const float cover = 0.5f - info.edgeDistance / std::min(3.0f, 2.0f * info.halfWidth);
        const float height = 1.0f - glm::smoothstep(0.42f, 0.55f, cover);
        return {glm::smoothstep(-0.12f, 0.65f, info.edgeDistance), height,
            1.0f - glm::smoothstep(0.0f, 1.35f, info.edgeDistance), true};
    }
    if (info.normalized > 2.2f) return {};
    const float broad = smoothNoise2D(point * 0.24f + glm::vec2(3.7f, -5.2f), 0x6F1A4B31u) * 0.65f +
        smoothNoise2D(point * 0.62f + glm::vec2(-8.1f, 4.9f), 0x2C7E914Du) * 0.35f;
    const float clump = smoothNoise2D(point * 1.45f + glm::vec2(16.7f, -4.9f), 0x9B41D207u);
    const float edgePerturb = (broad - 0.5f) * 0.58f;
    const float warpedNorm = info.normalized + edgePerturb;

    // Wheel track wear vs slightly grassier center ridge.
    const float trackFactor = glm::smoothstep(0.20f, 0.36f, info.normalized) *
        (1.0f - glm::smoothstep(0.54f, 0.80f, info.normalized));
    const float centerRidge = 1.0f - glm::smoothstep(0.0f, 0.34f, info.normalized);

    // Wide smooth density ramp from sparse clumpy road tufts to full meadow.
    const float outerRamp = glm::smoothstep(0.54f, 1.82f, warpedNorm);
    const float tuftChance = glm::smoothstep(0.38f, 0.84f, clump) *
        (0.08f + 0.22f * centerRidge) * (1.0f - 0.76f * trackFactor);
    const float density = std::clamp(std::max(outerRamp, tuftChance), 0.0f, 1.0f);

    // Height ramps smoothly from tiny trampled tufts on/beside the road to full height.
    const float heightT = glm::smoothstep(0.48f, 2.02f, warpedNorm + (clump - 0.5f) * 0.28f);
    const float heightScale = std::lerp(0.16f, 1.0f, heightT);

    // Color transition zone extends slightly wider than the bare mud core.
    const float verge = 1.0f - glm::smoothstep(0.50f, 2.00f, warpedNorm);
    return {density, heightScale, std::clamp(verge, 0.0f, 1.0f), true};
}

constexpr float kMinGrassNormalY = 0.72f;
constexpr float kFullGrassNormalY = 0.88f;

float flowerHeight(const TerrainScene& terrain, glm::vec2 point, float canopy, float variation) {
    const float localHeight = canopy * evaluateRoadGrassTransition(terrain, point).heightScale;
    return localHeight * std::lerp(0.80f, 1.05f, variation);
}

} // namespace

GrassCoverMask::GrassCoverMask(std::uint32_t width, std::uint32_t height, std::vector<std::uint8_t> red)
    : width_(width), height_(height), red_(std::move(red)) {
    if (!width_ || !height_ || red_.size() != static_cast<std::uint64_t>(width_) * height_) {
        throw std::invalid_argument("invalid grass cover mask dimensions");
    }
}

bool GrassCoverMask::contains(glm::vec2 worldPosition) const {
    if (empty()) return true;

    constexpr int angleCount = 360;
    constexpr int angleJitterRange = 120;
    static const auto rotations = [] {
        std::array<glm::vec2, angleCount> directions;
        for (int i = 0; i < angleCount; ++i) {
            const float angle = 2.0f * kPi * static_cast<float>(i) / angleCount;
            directions[i] = {std::cos(angle), std::sin(angle)};
        }
        return directions;
    }();
    const glm::vec2 scaled = worldPosition / kTileSize;
    const glm::vec2 block = glm::floor(scaled);
    const glm::vec2 local = scaled - block - 0.5f;
    // Use the world-space mask block to keep its rotation stable across rebuilds.
    const std::uint32_t seed = cellSeed(static_cast<int>(block.x), static_cast<int>(block.y), GrassLod::NearMesh);
    // Retain the original first layer's angle in each block.
    const auto phase = seed % angleCount;
    const auto jitter = hashBits(seed + 1u) % angleJitterRange;
    const glm::vec2 direction = rotations[(phase + jitter) % angleCount];
    const glm::vec2 rotated(direction.x * local.x - direction.y * local.y,
                            direction.y * local.x + direction.x * local.y);
    return matches(rotated + 0.5f);
}

bool GrassCoverMask::matches(glm::vec2 uv) const {
    const glm::vec2 texel = glm::fract(uv) * glm::vec2(width_, height_) - 0.5f;
    const glm::ivec2 low(glm::floor(texel));
    const glm::vec2 fraction = glm::fract(texel);
    const auto sample = [&](glm::ivec2 position) {
        const int x = (position.x + static_cast<int>(width_)) % static_cast<int>(width_);
        const int z = (position.y + static_cast<int>(height_)) % static_cast<int>(height_);
        return static_cast<float>(red_[std::size_t(z) * width_ + x]);
    };
    const float row0 = std::lerp(sample(low), sample(low + glm::ivec2(1, 0)), fraction.x);
    const float row1 = std::lerp(sample(low + glm::ivec2(0, 1)), sample(low + glm::ivec2(1, 1)), fraction.x);
    // The source's background starts at 127 rather than black.
    return std::lerp(row0, row1, fraction.y) >= 191.0f;
}

void GrassCoverage::setMeadowShading(bool enabled) {
    if (meadowShading_ == enabled) return;
    meadowShading_ = enabled;
    invalidate();
}

void GrassCoverage::setCoverMask(GrassCoverMask coverMask) {
    coverMask_ = std::move(coverMask);
    invalidate();
}

void GrassCoverage::setTerrainDetails(std::vector<TerrainDetailVariant> variants) {
    for (auto& layers : detailLayers_) layers.clear();
    for (std::size_t layer = 0; layer < variants.size(); ++layer) {
        detailLayers_[static_cast<std::size_t>(variants[layer].habitat)].push_back(layer);
    }
    terrainDetails_ = std::move(variants);
    invalidate();
}

void GrassCoverage::setDetailSurfaceMaterials(const std::array<glm::vec3, 256>& materials) {
    detailMaterials_ = materials;
    invalidate();
}

void GrassCoverage::setDetailTrees(std::vector<TerrainDetailTree> trees) {
    detailTrees_.clear();
    for (const auto& tree : trees) {
        const glm::vec2 point(tree.root.x, tree.root.z);
        const glm::ivec2 low(glm::floor((point - tree.radius) / kDetailSettings.cellSize));
        const glm::ivec2 high(glm::floor((point + tree.radius) / kDetailSettings.cellSize));
        for (int z = low.y; z <= high.y; ++z) {
            for (int x = low.x; x <= high.x; ++x) {
                detailTrees_[{x, z}].push_back(tree);
            }
        }
    }
    invalidate();
}

void GrassCoverage::setTreeBillboards(std::vector<GrassInstance> trees) {
    plantedWoods_ = {};
    plantedWoods_.minimum = glm::vec3(std::numeric_limits<float>::max());
    plantedWoods_.maximum = glm::vec3(std::numeric_limits<float>::lowest());
    for (const auto& tree : trees) plantedWoods_.append(tree, 0.0f);
    anchor_.reset();
}

void GrassCoverage::removeTreeBillboard(glm::vec3 root) {
    // The tree is near the player, so the distant card is already culled.
    // Refresh it on the next coverage update without rebuilding all grass on impact.
    std::erase_if(plantedWoods_.instances, [root](const GrassInstance& instance) {
        return glm::vec3(instance.rootHeight) == root;
    });
}

void GrassCoverage::invalidate() {
    anchor_.reset();
    meadowSeed_.reset();
    for (auto& cache : cells_) cache.clear();
    instances_.clear();
    ranges_.clear();
}

glm::vec4 grassFadeDistances(GrassLod lod, bool meadowShading) {
    auto fade = settings(lod).fade;
    if (meadowShading && kGrassCrossCardsEnabled) {
        // Switch to the wide triangular tufts while the thin strips still cover pixels.
        constexpr glm::vec2 overlap{18.0f, 29.0f};
        if (lod == GrassLod::NearMesh) { fade.z = overlap.x; fade.w = overlap.y; }
        if (lod == GrassLod::CrossCard) { fade.x = overlap.x; fade.y = overlap.y; }
    }
    return fade;
}

void GrassCoverage::Cell::append(const GrassInstance& instance, float maxWidth) {
    const glm::vec3 root(instance.rootHeight);
    const float height = instance.rootHeight.w;
    const float reach = height + maxWidth + 0.9f;
    minimum = glm::min(minimum, root - glm::vec3(reach, 1.1f, reach));
    maximum = glm::max(maximum, root + glm::vec3(reach, height, reach));
    instances.push_back(instance);
}

void GrassCoverage::appendCell(
    const TerrainScene& terrain, GrassLod lod, CellCoordinate coordinate, Cell& cell
) const {
    cell.minimum = glm::vec3(std::numeric_limits<float>::max());
    cell.maximum = glm::vec3(std::numeric_limits<float>::lowest());
    if (lod == GrassLod::TerrainDetail) {
        scatterTerrainDetails(terrain, coordinate, cell);
        return;
    }
    const auto& lodSettings = settings(lod);
    const int count = lodSettings.samplesPerSide;
    const float spacing = lodSettings.cellSize / static_cast<float>(count);
    const bool flower = !isGrassVegetation(lod);
    const bool bladeMesh = lod == GrassLod::NearMesh;
    const bool yellowFlower = lod == GrassLod::YellowFlowerCard;
    const float flowerChance = yellowFlower ? 0.39f : 0.05f;
    constexpr float groundOffset = 0.012f;
    constexpr float baseClearanceRatio = 0.06f;
    const auto append = [&](glm::vec3 root, glm::vec3 normal, float height, float widthOrSeed,
                            float yaw, float tiltSeed, std::uint32_t seed, float variation,
                            const GrassSample& map, float roadVerge = 0.0f) {
        // A fixed offset would leave millimeter-height blades floating above the ground.
        root.y += std::min(groundOffset, height * baseClearanceRatio);
        GrassInstance instance{
            glm::vec4(root, height), glm::vec4(normal, widthOrSeed),
            glm::vec4(yaw, tiltSeed, hash01(seed + 8u), variation)
        };
        if (isGrassVegetation(lod)) {
            const auto channel = [](float value) {
                return static_cast<std::uint16_t>(std::clamp(value, 0.0f, 1.0f) * 65535.0f + 0.5f);
            };
            // Encode roadside verge blend in alpha while keeping alpha strictly > 0.
            const float encodedAlpha = std::clamp(1.0f - 0.85f * std::clamp(roadVerge, 0.0f, 1.0f), 0.15f, 1.0f);
            instance.mapColor = {channel(map.color.r), channel(map.color.g), channel(map.color.b), channel(encodedAlpha)};
        }
        cell.append(instance, bladeMesh ? GrassGrowthSettings::kMaxBladeWidth : widthOrSeed);
    };

    for (int z = 0; z < count; ++z) {
        for (int x = 0; x < count; ++x) {
            const int gx = coordinate.first * count + x;
            const int gz = coordinate.second * count + z;
            const std::uint32_t seed = cellSeed(gx, gz, lod);
            if (lod == GrassLod::DistantWoods) {
                const glm::vec2 point = (glm::vec2(gx, gz) + glm::vec2(hash01(seed), hash01(seed + 1u))) * spacing;
                const float grove = smoothNoise2D(point * 0.014f, 0x4129AE73u) * 0.74f +
                    smoothNoise2D(point * 0.051f, 0x83AB43C7u) * 0.26f;
                if (grove < 0.59f + 0.095f * hash01(seed + 2u)) continue;
                const auto map = terrain.grassAtWorld(point);
                if (!map || map->height < 0.10f) continue;
                const auto ground = terrain.renderedHeightAtWorld(point);
                if (!ground || terrain.waterHeightAtWorld(point).value_or(*ground) > *ground) continue;
                // Keep the silhouettes off cliffs, even if their coarse grass map spills over an edge.
                const float east = terrain.renderedHeightAtWorld(point + glm::vec2(2, 0)).value_or(*ground);
                const float north = terrain.renderedHeightAtWorld(point + glm::vec2(0, 2)).value_or(*ground);
                if (std::hypot(east - *ground, north - *ground) > 1.8f) continue;
                const auto road = terrain.roadInfoAtWorld(point);
                if (road.valid && road.normalized < 1.48f) continue;
                const float height = std::lerp(5.0f, 13.5f, hash01(seed + 3u));
                const glm::vec4 foot(point.x, *ground - 0.35f, point.y, height);
                // Row-major atlas: spreading green, dark oak, gold, upright green.
                const float pick = hash01(seed + 4u);
                const float tile = pick < 0.40f ? 0.f : pick < 0.72f ? 1.f : pick < 0.82f ? 2.f : 3.f;
                cell.append({foot, {0, 1, 0, 0}, {0, tile, 0, hash01(seed + 5u)}}, 0.0f);
                continue;
            }
            if (flower && hash01(seed) > flowerChance) continue;
            const glm::vec2 point = (glm::vec2(gx, gz) + glm::vec2(
                0.12f + hash01(seed + 1u) * 0.76f, 0.12f + hash01(seed + 2u) * 0.76f
            )) * spacing;
            RoadGrassTransition pointRoad{};
            if (!bladeMesh) {
                if (flower) {
                    const auto info = terrain.roadInfoAtWorld(point);
                    if (info.valid && info.normalized < 1.25f) continue;
                } else {
                    pointRoad = evaluateRoadGrassTransition(terrain, point, meadowShading_);
                    if (pointRoad.nearRoad && hash01(seed + 13u) > pointRoad.density) continue;
                }
            }
            const auto map = terrain.grassAtWorld(point);
            const float grassHeight = map ? map->height : 0.0f;
            if (!map || (!bladeMesh && grassHeight <= 0.0f)) continue;
            const float heightVariation = hash01(seed + 4u);
            const float canopy = grassHeight * kMappedGrassHeight;
            const float cardHeight = canopy * std::lerp(0.90f, 1.10f, heightVariation) * pointRoad.heightScale;
            const float cardWidth = cardHeight * 1.75f;
            if (lod == GrassLod::CrossCard && cardWidth <= kGrassCardMinWidth) continue;
            const auto ground = terrain.renderedHeightAtWorld(point);
            if (!ground) continue;
            if (!bladeMesh) {
                const auto water = terrain.waterHeightAtWorld(point);
                if (water && *water > *ground + 0.02f) continue;
            }

            constexpr float probe = 0.28f;
            const glm::vec2 dx(probe, 0.0f);
            const glm::vec2 dz(0.0f, probe);
            const glm::vec3 normal = glm::normalize(glm::vec3(
                terrain.renderedHeightAtWorld(point - dx).value_or(*ground) -
                    terrain.renderedHeightAtWorld(point + dx).value_or(*ground),
                2.0f * probe,
                terrain.renderedHeightAtWorld(point - dz).value_or(*ground) -
                    terrain.renderedHeightAtWorld(point + dz).value_or(*ground)
            ));
            if (normal.y <= kMinGrassNormalY) continue;
            const float slopeScale = glm::smoothstep(kMinGrassNormalY, kFullGrassNormalY, normal.y);

            const glm::vec3 root(point.x, *ground, point.y);
            const float yaw = hash01(seed + 5u) * 2.0f * kPi;
            if (bladeMesh) {
                const int blades = meadowShading_ ? 16 : 24;
                for (int blade = 0; blade < blades; ++blade) {
                    const auto bladeSeed = hashBits(seed + static_cast<std::uint32_t>(blade + 1));
                    const float angle = yaw + kGoldenAngle * static_cast<float>(blade);
                    const float radius = 0.36f * std::sqrt(static_cast<float>(blade) / blades) *
                        std::lerp(0.76f, 1.18f, hash01(bladeSeed + 6u));
                    const glm::vec2 offset = glm::vec2(std::cos(angle), std::sin(angle)) * radius;
                    const glm::vec2 bladePoint = point + offset;
                    if (!coverMask_.contains(bladePoint)) continue;
                    const RoadGrassTransition bladeRoad = evaluateRoadGrassTransition(terrain, bladePoint, meadowShading_);
                    if (bladeRoad.nearRoad && hash01(bladeSeed + 13u) > bladeRoad.density) continue;
                    const auto bladeMap = terrain.grassAtWorld(bladePoint);
                    if (!bladeMap || bladeMap->height <= 0.0f) continue;
                    const auto bladeGround = terrain.renderedHeightAtWorld(bladePoint);
                    if (!bladeGround) continue;
                    const auto water = terrain.waterHeightAtWorld(bladePoint);
                    if (water && *water > *bladeGround + 0.02f) continue;
                    const float bladeHeight = bladeMap->height * kMappedGrassHeight * slopeScale * bladeRoad.heightScale;
                    const float bladeYaw = angle + std::lerp(-0.95f, 0.95f, hash01(bladeSeed + 5u));
                    const float variation = hash01(bladeSeed + 9u);
                    const glm::ivec2 clumpCell(glm::floor(bladePoint / 1.6f));
                    const float clumpHeightScale = std::lerp(0.84f, 1.16f,
                        gridHash01(clumpCell.x, clumpCell.y, 0x3C6EF372u));
                    // Multi-tiered botanical height layering: shorter under-blades + medium body + arching tips.
                    float heightScale = std::lerp(0.66f, 1.18f, hash01(bladeSeed + 1u)) * clumpHeightScale;
                    float widthSeed = hash01(bladeSeed + 2u);
                    if (bladeMap->height >= 0.35f && bladeRoad.verge < 0.25f && hash01(bladeSeed + 10u) < 0.05f) {
                        heightScale *= std::lerp(1.20f, 1.42f, hash01(bladeSeed + 11u));
                        widthSeed *= 0.62f;
                    }
                    append({bladePoint.x, *bladeGround, bladePoint.y}, normal,
                           bladeHeight * heightScale, widthSeed, bladeYaw,
                           hash01(bladeSeed + 3u), bladeSeed, variation, *bladeMap, bladeRoad.verge);
                }
            } else {
                float height = cardHeight * slopeScale;
                float width = cardWidth * slopeScale;
                if (flower) {
                    height = flowerHeight(terrain, point, canopy * slopeScale, heightVariation);
                    width = yellowFlower ? std::min(0.092f, height * 0.092f)
                                         : std::min(0.42f, height * 0.65f);
                } else if (width <= kGrassCardMinWidth) continue;
                const float shade = hash01(seed + 9u);
                const float tilt = hash01(seed + 6u);
                append(root, normal, height, width, yaw, tilt, seed, shade, *map, pointRoad.verge);
                if (flower) {
                    append(root, normal, height, width, yaw + kPi * 0.5f, tilt, seed, shade, *map);
                }
            }
        }
    }
}

void GrassCoverage::scatterTerrainDetails(
    const TerrainScene& terrain, CellCoordinate coordinate, Cell& cell
) const {
    using Habitat = TerrainDetailHabitat;
    const auto layers = [&](Habitat habitat) -> const auto& {
        return detailLayers_[static_cast<std::size_t>(habitat)];
    };
    const glm::vec2 origin = glm::vec2(coordinate.first, coordinate.second) * kDetailSettings.cellSize;
    const auto trees = detailTrees_.find(coordinate);
    constexpr std::array<glm::vec2, 4> axes{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    constexpr std::array<glm::vec2, 4> diagonals{{{0.7071f, 0.7071f}, {-0.7071f, 0.7071f},
        {0.7071f, -0.7071f}, {-0.7071f, -0.7071f}}};
    const auto grassHeightAt = [&](glm::vec2 point) {
        // In the painted meadow, flowers can also occupy openings between blade clumps.
        return (meadowShading_ || coverMask_.contains(point))
            ? terrain.grassAtWorld(point).value_or(GrassSample{}).height : 0.0f;
    };
    const auto inMeadow = [&](glm::vec2 point) {
        constexpr float minGrassHeight = 0.14f;
        return grassHeightAt(point) >= minGrassHeight &&
            std::count_if(axes.begin(), axes.end(), [&](glm::vec2 direction) {
                return grassHeightAt(point + direction * 0.48f) >= minGrassHeight;
            }) >= 3;
    };
    struct Surface {
        float height;
        glm::vec3 normal;
        glm::vec3 material; // Exposed rock or snow, beach sand, and gravel.
    };
    const auto surfaceAt = [&](glm::vec2 point, float minNormalY, float clearance) -> std::optional<Surface> {
        if (terrain.roadContains(point)) return std::nullopt;
        const auto height = terrain.renderedHeightAtWorld(point);
        if (!height) return std::nullopt;
        const auto water = terrain.waterHeightAtWorld(point);
        if (water && *water + 0.03f >= *height) return std::nullopt;

        const auto slope = [&](glm::vec2 axis) -> std::optional<float> {
            const auto low = point - axis * clearance;
            const auto high = point + axis * clearance;
            if (terrain.roadContains(low) || terrain.roadContains(high)) return std::nullopt;
            const auto a = terrain.renderedHeightAtWorld(low);
            const auto b = terrain.renderedHeightAtWorld(high);
            if (!a || !b || std::abs(*height - (*a + *b) * 0.5f) > 0.06f) return std::nullopt;
            return *a - *b;
        };
        const auto x = slope(axes[0]);
        const auto z = slope(axes[2]);
        if (!x || !z) return std::nullopt;
        const glm::vec3 normal = glm::normalize(glm::vec3(*x, 2.0f * clearance, *z));
        if (normal.y < minNormalY) return std::nullopt;
        const auto material = terrain.materialWeightsAtWorld(point, detailMaterials_).value_or(glm::vec3(0.0f));
        return Surface{*height, normal, material};
    };
    const auto nearShore = [&](glm::vec2 point, float height) {
        const auto waterAt = [&](glm::vec2 probe) {
            const auto water = terrain.waterHeightAtWorld(probe);
            if (!water || height - *water > 2.0f || *water - height > 0.75f) return false;
            const auto ground = terrain.renderedHeightAtWorld(probe);
            return ground && *ground < *water;
        };
        for (const float radius : {1.6f, 4.5f}) {
            for (const auto direction : axes) {
                if (waterAt(point + direction * radius)) return true;
            }
            for (const auto direction : diagonals) {
                if (waterAt(point + direction * radius)) return true;
            }
        }
        return false;
    };
    const auto emit = [&](glm::vec2 point, const Surface& surface, std::size_t layer,
                          std::uint32_t seed, bool plant, float scaleBoost = 1.0f) {
        const auto& variant = (*terrainDetails_)[layer];
        const float scale = std::lerp(0.72f, 1.12f, hash01(seed + 4u)) * scaleBoost;
        float width = variant.width * scale;
        float height = variant.height * scale;
        if (plant) {
            const float slope = glm::smoothstep(kMinGrassNormalY, kFullGrassNormalY, surface.normal.y);
            const float canopy = grassHeightAt(point) * kMappedGrassHeight * slope;
            height = flowerHeight(terrain, point, canopy, hash01(seed + 6u));
            width = std::min(width, height * (variant.shape == TerrainDetailShape::Petal ? 0.45f : 1.0f));
        }
        const glm::vec3 root(point.x, surface.height + (plant ? 0.005f : 0.010f), point.y);
        const float yaw = hash01(seed + 5u) * 2.0f * kPi;
        if (meadowShading_ && plant && variant.habitat == Habitat::Meadow) {
            // The shared meadow disc is oriented toward the light. One stem
            // and one bloom replace the two pairs of intersecting cards.
            const float size = std::lerp(0.078f, 0.148f, hash01(seed + 2u));
            const float stalk = height * std::lerp(0.97f, 1.28f, hash01(seed + 3u));
            for (auto shape : {TerrainDetailShape::Stem, TerrainDetailShape::MeadowBloom}) {
                cell.append({glm::vec4(root, stalk), glm::vec4(surface.normal, size),
                    glm::vec4(yaw, static_cast<float>(shape), hash01(seed + 8u), static_cast<float>(layer))}, size);
            }
            return;
        }
        const auto append = [&](float angle, float cardWidth, TerrainDetailShape shape) {
            cell.append({glm::vec4(root, height), glm::vec4(surface.normal, cardWidth),
                glm::vec4(angle, static_cast<float>(shape), hash01(seed + 8u), static_cast<float>(layer))}, cardWidth);
        };
        append(yaw, width, variant.shape);
        if (plant) {
            append(yaw + kPi * 0.5f, width, variant.shape);
        }
        if (variant.shape == TerrainDetailShape::Petal) {
            // The shader needs the bloom diameter to end both stems at its center.
            append(yaw, width, TerrainDetailShape::Stem);
            append(yaw + kPi * 0.5f, width, TerrainDetailShape::Stem);
        }
    };

    // A patch uses one species. Each stem is tested independently at its own root.
    const int patchesPerSide = meadowShading_ ? 4 : 2;
    const float patchSize = kDetailSettings.cellSize / patchesPerSide;
    for (int z = 0; z < patchesPerSide; ++z) {
        for (int x = 0; x < patchesPerSide; ++x) {
            const auto seed = cellSeed(coordinate.first * patchesPerSide + x,
                coordinate.second * patchesPerSide + z, GrassLod::TerrainDetail);
            const float patchRoll = hash01(seed);
            if (patchRoll >= 0.88f) continue;
            const glm::vec2 patchOrigin = origin + glm::vec2(x, z) * patchSize;
            glm::vec2 center;
            std::optional<Surface> ground;
            for (std::uint32_t attempt = 0; attempt < 4; ++attempt) {
                const auto anchorSeed = hashBits(seed ^ (0xA4F4EAB1u + attempt));
                center = patchOrigin + glm::vec2(
                    std::lerp(0.28f, 0.72f, hash01(anchorSeed + 1u)),
                    std::lerp(0.28f, 0.72f, hash01(anchorSeed + 2u))) * patchSize;
                if (!inMeadow(center)) continue;
                const auto surface = surfaceAt(center, 0.81f, 0.28f);
                if (!surface || surface->material.x > 0.55f) continue;
                ground = surface;
                break;
            }
            if (!ground) continue;
            const bool shore = ground->material.y >= 0.32f && nearShore(center, ground->height);
            if (!shore && ground->material.y > 0.55f) continue;
            const Habitat habitat = shore && (ground->material.y > 0.55f || hash01(seed + 3u) < 0.65f)
                ? Habitat::ShorePlant : Habitat::Meadow;
            float clusterValue = 0.0f;
            if (habitat == Habitat::Meadow) {
                if (meadowFlowers_) continue; // The field mesh owns the flower clumps.
                const float clusterRaw = smoothNoise2D(center / 14.0f, 0x517CC1B7u) * 0.72f +
                    smoothNoise2D(center / 6.5f + glm::vec2(7.3f, -4.1f), 0x9E3779B1u) * 0.28f;
                clusterValue = glm::smoothstep(0.32f, 0.72f, clusterRaw);
                const float meadowChance = meadowShading_ ? std::lerp(0.32f, 0.88f, clusterValue)
                                                          : std::lerp(0.17f, 0.86f, clusterValue);
                if (patchRoll >= meadowChance) continue;
            } else if (patchRoll >= 0.70f) {
                continue;
            }
            const auto& candidates = layers(habitat);
            if (candidates.empty()) continue;
            const auto layer = candidates[hashBits(seed + 10u) % candidates.size()];
            int stems = habitat == Habitat::Meadow
                ? (clusterValue >= 0.45f
                    ? 6 + static_cast<int>(hashBits(seed + 11u) % 5u)
                    : 2 + static_cast<int>(hashBits(seed + 11u) % 3u))
                : (3 + static_cast<int>(hashBits(seed + 11u) % 4u));
            if (meadowShading_ && habitat == Habitat::Meadow) stems *= 2;
            const float scaleBoost = habitat == Habitat::Meadow
                ? std::lerp(1.0f, 1.18f, clusterValue)
                : 1.0f;
            const float phase = hash01(seed + 6u) * 2.0f * kPi;
            const auto stemSurfaceAt = [&](glm::vec2 point) -> std::optional<Surface> {
                if (!inMeadow(point)) return std::nullopt;
                const auto surface = surfaceAt(point, 0.81f, 0.28f);
                if (!surface || surface->material.x > 0.55f) return std::nullopt;
                if (habitat == Habitat::ShorePlant && (surface->material.y < 0.25f ||
                    !nearShore(point, surface->height))) return std::nullopt;
                if (habitat == Habitat::Meadow && surface->material.y > 0.55f) return std::nullopt;
                return surface;
            };
            emit(center, *ground, layer, hashBits(seed + 12u), true, scaleBoost);
            for (int i = 1; i < stems; ++i) {
                const auto stemSeed = hashBits(seed + 12u + static_cast<std::uint32_t>(i));
                const float angle = phase + kGoldenAngle * i;
                const glm::vec2 direction(std::cos(angle), std::sin(angle));
                const float minRadius = (habitat == Habitat::Meadow && clusterValue >= 0.45f) ? 0.30f : 0.45f;
                const float maxRadius = (habitat == Habitat::Meadow && clusterValue >= 0.45f) ? 0.82f : 1.05f;
                const float radius = std::lerp(minRadius, maxRadius, hash01(stemSeed + 7u));
                glm::vec2 point = center + direction * radius;
                auto surface = stemSurfaceAt(point);
                if (!surface) {
                    point = center + direction * (radius * 0.62f);
                    surface = stemSurfaceAt(point);
                }
                if (surface) emit(point, *surface, layer, stemSeed, true, scaleBoost);
            }
        }
    }

    const int count = kDetailSettings.samplesPerSide;
    const float spacing = kDetailSettings.cellSize / count;
    for (int z = 0; z < count; ++z) {
        for (int x = 0; x < count; ++x) {
            const auto seed = hashBits(cellSeed(coordinate.first * count + x,
                coordinate.second * count + z, GrassLod::TerrainDetail) ^ 0x42DA41C5u);
            const float chance = hash01(seed);
            if (chance >= 0.32f) continue;
            const glm::vec2 point = origin + (glm::vec2(x, z) + glm::vec2(
                0.12f + hash01(seed + 1u) * 0.76f, 0.12f + hash01(seed + 2u) * 0.76f)) * spacing;
            if (grassHeightAt(point) > 0.21f) continue;
            const auto ground = surfaceAt(point, 0.86f, 0.28f);
            if (!ground) continue;

            bool underTree = false;
            bool atTrunk = false;
            if (trees != detailTrees_.end()) {
                for (const auto& tree : trees->second) {
                    if (std::abs(ground->height - tree.root.y) > 2.5f) continue;
                    const float distance = glm::distance(point, glm::vec2(tree.root.x, tree.root.z));
                    underTree |= distance <= tree.radius;
                    atTrunk |= distance < 0.45f;
                }
            }
            if (atTrunk) continue;
            Habitat habitat;
            if (ground->material.y >= 0.55f && chance < 0.08f && !layers(Habitat::Shell).empty() &&
                nearShore(point, ground->height)) {
                habitat = Habitat::Shell;
            } else if (underTree && ground->material.x < 0.55f && ground->material.y < 0.48f &&
                (!layers(Habitat::LeafLitter).empty() || !layers(Habitat::Wood).empty()) &&
                chance < 0.25f) {
                const bool wood = !layers(Habitat::Wood).empty() &&
                    (chance < 0.045f || layers(Habitat::LeafLitter).empty());
                habitat = wood ? Habitat::Wood : Habitat::LeafLitter;
            } else if (ground->material.z >= 0.34f && chance < 0.17f) {
                habitat = Habitat::Gravel;
            } else {
                continue;
            }
            const auto& candidates = layers(habitat);
            if (!candidates.empty()) emit(point, *ground, candidates[hashBits(seed + 10u) % candidates.size()],
                seed, false);
        }
    }

    // Scatter random pebbles and occasional larger flat stones along dirt roads.
    const auto& stoneLayers = layers(Habitat::Gravel);
    if (terrain.hasRoadLayout() && !stoneLayers.empty()) {
        constexpr int roadSamples = 10;
        const float roadSpacing = kDetailSettings.cellSize / roadSamples;
        for (int z = 0; z < roadSamples; ++z) {
            for (int x = 0; x < roadSamples; ++x) {
                const auto seed = hashBits(cellSeed(coordinate.first * roadSamples + x,
                    coordinate.second * roadSamples + z, GrassLod::TerrainDetail) ^ 0x7A3C91E5u);
                const glm::vec2 point = origin + (glm::vec2(x, z) + glm::vec2(
                    0.10f + hash01(seed + 1u) * 0.80f, 0.10f + hash01(seed + 2u) * 0.80f)) * roadSpacing;
                const auto road = terrain.roadInfoAtWorld(point);
                if (!road.valid || road.normalized > 1.18f) continue;

                // Concentrate stones along the center ridge and near shoulders, with organic clustering.
                const float centerBias = 1.0f - glm::smoothstep(0.0f, 0.42f, road.normalized);
                const float shoulderBias = glm::smoothstep(0.55f, 0.85f, road.normalized) *
                    (1.0f - glm::smoothstep(0.95f, 1.20f, road.normalized));
                const float cluster = smoothNoise2D(point * 0.55f + glm::vec2(4.2f, -9.7f), 0x4E81A2C3u);
                const float chance = (0.14f + 0.24f * centerBias + 0.16f * shoulderBias) *
                    std::lerp(0.45f, 1.45f, cluster);
                if (hash01(seed) >= chance) continue;

                const auto height = terrain.renderedHeightAtWorld(point);
                if (!height) continue;
                const auto water = terrain.waterHeightAtWorld(point);
                if (water && *water + 0.03f >= *height) continue;
                constexpr float clearance = 0.24f;
                const auto hL = terrain.renderedHeightAtWorld(point - axes[0] * clearance);
                const auto hR = terrain.renderedHeightAtWorld(point + axes[0] * clearance);
                const auto hD = terrain.renderedHeightAtWorld(point - axes[2] * clearance);
                const auto hU = terrain.renderedHeightAtWorld(point + axes[2] * clearance);
                if (!hL || !hR || !hD || !hU) continue;
                const glm::vec3 normal = glm::normalize(glm::vec3(*hL - *hR, 2.0f * clearance, *hD - *hU));
                if (normal.y < 0.82f) continue;

                const float sizeRoll = hash01(seed + 7u);
                const float scaleBoost = sizeRoll > 0.88f
                    ? std::lerp(1.35f, 1.95f, hash01(seed + 9u))
                    : std::lerp(0.56f, 1.18f, sizeRoll);
                const std::size_t layer = stoneLayers[hashBits(seed + 10u) % stoneLayers.size()];
                const auto& variant = (*terrainDetails_)[layer];
                const float baseScale = std::lerp(0.76f, 1.12f, hash01(seed + 4u)) * scaleBoost;
                const float width = variant.width * baseScale * std::lerp(0.85f, 1.28f, hash01(seed + 11u));
                const float stoneLen = variant.height * baseScale * std::lerp(0.82f, 1.18f, hash01(seed + 12u));
                const glm::vec3 root(point.x, *height + 0.018f, point.y);
                const float yaw = hash01(seed + 5u) * 2.0f * kPi;
                cell.append({glm::vec4(root, stoneLen), glm::vec4(normal, width),
                    glm::vec4(yaw, static_cast<float>(TerrainDetailShape::Stone), hash01(seed + 8u),
                              static_cast<float>(layer))}, std::max(width, stoneLen));
            }
        }
    }
}

void GrassCoverage::scatterMeadow(const TerrainScene& terrain) {
    // The reference shuffles a jittered grid by a coprime stride. Keep the
    // four random values in rootHeight and use a reproducible scene seed.
    std::uint32_t state = terrain.meadow()->seed;
    const auto random = [&] { return hash01(state++); };
    const auto scatter = [&](GrassLod lod, int count, float span) {
        const int side = static_cast<int>(std::ceil(std::sqrt(count)));
        const float cell = span / side;
        ranges_.push_back({lod, static_cast<std::uint32_t>(instances_.size()),
            static_cast<std::uint32_t>(count), terrain.boundsMinimum(), terrain.boundsMaximum()});
        for (int i = 0; i < count; ++i) {
            const int k = (i * 7919) % (side * side);
            const glm::vec4 tuft{(k % side + random()) * cell, (k / side + random()) * cell,
                                 random() * 2.0f * kPi, random()};
            instances_.push_back({tuft, {}, {}});
        }
    };
    instances_.reserve(20000);
    scatter(GrassLod::NearMesh, 11000, 34);
    scatter(GrassLod::CrossCard, 9000, 96);
    meadowSeed_ = terrain.meadow()->seed;
}

bool GrassCoverage::update(const TerrainScene& terrain, glm::vec2 center) {
    if (!std::isfinite(center.x) || !std::isfinite(center.y)) return false;
    if (terrain.isMeadow()) {
        // The shader wraps both patches around the view. Changing the camera
        // never requires CPU scatter, a new upload, or compute compaction.
        if (meadowSeed_ == terrain.meadow()->seed) return false;
        invalidate();
        scatterMeadow(terrain);
        return true;
    }
    if (meadowSeed_) invalidate();
    const glm::vec2 terrainMin(terrain.boundsMinimum().x, terrain.boundsMinimum().z);
    const glm::vec2 terrainMax(terrain.boundsMaximum().x, terrain.boundsMaximum().z);
    const float reach = meadowShading_ && kGrassCrossCardsEnabled ? kWoodSettings.fade.w : kCrossCardSettings.fade.w;
    const glm::vec2 limit(reach + kAnchorPadding + kAnchorSize);
    center = glm::clamp(center, terrainMin - limit, terrainMax + limit);
    const glm::ivec2 rounded(glm::floor(center / kAnchorSize));
    const CellCoordinate anchor{rounded.x, rounded.y};
    if (anchor_ == anchor) return false;
    if (!terrain.grassTileCount()) {
        invalidate();
        anchor_ = anchor;
        return true;
    }
    ++generation_;
    instances_.clear();
    ranges_.clear();
    const glm::vec2 origin = (glm::vec2(rounded) + 0.5f) * kAnchorSize;
    for (std::size_t layer = 0; layer < cells_.size(); ++layer) {
        const auto lod = kGrassLods[layer];
        if constexpr (!kGrassCrossCardsEnabled) {
            if (lod == GrassLod::CrossCard) continue;
        }
        if (lod == GrassLod::DistantWoods) {
            if (!meadowShading_ || !kGrassCrossCardsEnabled) continue;
            // Real trees persist beyond the decorative cell cache. Keep both
            // batches contiguous for the same compute/indirect draw.
            if (!plantedWoods_.instances.empty()) {
                ranges_.push_back({lod, static_cast<std::uint32_t>(instances_.size()),
                    static_cast<std::uint32_t>(plantedWoods_.instances.size()),
                    plantedWoods_.minimum, plantedWoods_.maximum});
                instances_.insert(instances_.end(), plantedWoods_.instances.begin(), plantedWoods_.instances.end());
            }
        } else if (lod == GrassLod::TerrainDetail) {
            if (!terrainDetails_ || terrainDetails_->empty()) continue;
        } else if (!isGrassVegetation(lod) && terrainDetails_) {
            continue;
        }
        const auto& lodSettings = settings(lod);
        auto& cache = cells_[layer];
        const float span = lodSettings.cellSize;
        const float far = grassFadeDistances(lod, meadowShading_).w + kAnchorPadding;
        const glm::ivec2 first(glm::floor(glm::max(origin - far, terrainMin) / span));
        const glm::ivec2 last(glm::floor(glm::min(origin + far, terrainMax) / span));
        for (int z = first.y; z <= last.y; ++z) {
            for (int x = first.x; x <= last.x; ++x) {
                const glm::vec2 minimum = glm::vec2(x, z) * span;
                if (!intersectsDisk(origin, minimum, minimum + span, far)) continue;
                const CellCoordinate coordinate{x, z};
                auto [it, inserted] = cache.try_emplace(coordinate);
                if (inserted) appendCell(terrain, lod, coordinate, it->second);
                auto& cell = it->second;
                cell.lastUse = generation_;
                if (cell.instances.empty()) continue;
                ranges_.push_back({
                    lod, static_cast<std::uint32_t>(instances_.size()),
                    static_cast<std::uint32_t>(cell.instances.size()), cell.minimum, cell.maximum
                });
                instances_.insert(instances_.end(), cell.instances.begin(), cell.instances.end());
            }
        }
    }
    for (auto& cache : cells_) {
        std::erase_if(cache, [this](const auto& item) {
            return item.second.lastUse != generation_;
        });
    }
    anchor_ = anchor;
    return true;
}

} // namespace VulkCore
