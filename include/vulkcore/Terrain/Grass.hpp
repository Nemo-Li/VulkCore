#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "vulkcore/Gameplay/PlayerSettings.hpp"

namespace VulkCore {

class TerrainScene;

enum class GrassLod : std::uint32_t {
    NearMesh = 0,
    CrossCard = 1,
    // Keep the saved wildflower node IDs and seeds.
    FlowerCard = 3,
    YellowFlowerCard = 4,
    TerrainDetail = 5,
};

inline constexpr std::array kGrassLods{
    GrassLod::NearMesh, GrassLod::CrossCard, GrassLod::FlowerCard, GrassLod::YellowFlowerCard,
    GrassLod::TerrainDetail
};

// Numeric values are carried in the vertex stream for shader_grass.vert.
enum class TerrainDetailShape { Upright, Petal, Ground, Stone, Stem };

enum class TerrainDetailHabitat { Meadow, ShorePlant, LeafLitter, Gravel, Shell, Wood, Count };

struct TerrainDetailVariant {
    TerrainDetailShape shape;
    float width;
    float height; // Depth for ground details.
    TerrainDetailHabitat habitat;
};

struct TerrainDetailTree {
    glm::vec3 root;
    float radius;
};

#ifdef VULKCORE_OHOS
inline constexpr bool kGrassCrossCardsEnabled = false;
#else
inline constexpr bool kGrassCrossCardsEnabled = true;
#endif

inline std::optional<GrassLod> grassLodForLayer(std::uint32_t layer) {
    for (const auto lod : kGrassLods) {
        if (layer == static_cast<std::uint32_t>(lod)) return lod;
    }
    return std::nullopt;
}

inline constexpr bool isGrassVegetation(GrassLod lod) {
    return lod == GrassLod::NearMesh || lod == GrassLod::CrossCard;
}

// One sample of the linear GrassCoverAlb red channel with a rotation per world XZ block.
class GrassCoverMask {
public:
    static constexpr float kTileSize = 12.0f;
    GrassCoverMask() = default;
    GrassCoverMask(std::uint32_t width, std::uint32_t height, std::vector<std::uint8_t> red);
    bool contains(glm::vec2 worldPosition) const;
    bool empty() const { return red_.empty(); }

private:
    bool matches(glm::vec2 uv) const;

    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    std::vector<std::uint8_t> red_;
};

struct GrassGrowthSettings {
    static constexpr float kMaxTilt = 60.0f;
    static constexpr float kMinNoiseSize = 0.25f;
    static constexpr float kMaxNoiseSize = 12.0f;
    static constexpr float kMinBladeWidth = 0.005f;
    static constexpr float kMaxBladeWidth = 0.20f;

    float minimumTilt = 6.0f; // Degrees from the ground normal.
    float maximumTilt = 28.0f;
    float noiseSize = 3.4f; // Terrain units per noise cell.
    float minimumBladeWidth = 0.032f; // Terrain units at the blade base.
    float maximumBladeWidth = 0.056f;
};

// Per-instance vertex stream shared by the curved blade and card templates.
struct GrassInstance {
    glm::vec4 rootHeight;
    glm::vec4 normalWidth; // xyz ground normal, w blade width seed or flower card width
    glm::vec4 motion; // yaw, tilt seed, wind phase, shape variation
    std::array<std::uint16_t, 4> mapColor{}; // Linear RGB tint and a separate map-present flag
};

struct GrassDrawRange {
    GrassLod lod;
    std::uint32_t firstInstance;
    std::uint32_t instanceCount;
    glm::vec3 minimum;
    glm::vec3 maximum;
};

inline constexpr char kGrassVertexShader[] = "shader_grass.vert";
// LOD1 tufts narrower than this cannot cover the 0.40-unit placement grid.
inline constexpr float kGrassCardMinWidth = 0.30f;
inline constexpr float kDefaultGrassHeight = PlayerSettings::kBotwLinkHeight * 0.73f;
inline constexpr std::array<std::uint16_t, 21> kGrassIndices{
    0, 1, 2, 1, 3, 2, 2, 3, 4, 3, 5, 4, 4, 5, 6, 5, 7, 6, 6, 7, 8
};

glm::vec4 grassFadeDistances(GrassLod lod);

class GrassCoverage {
public:
    // Returns true when the active cells change. Distance fades and frustum
    // visibility use the actual camera every frame, including when stationary.
    bool update(const TerrainScene& terrain, glm::vec2 center);
    void setCoverMask(GrassCoverMask coverMask);
    void setTerrainDetails(std::vector<TerrainDetailVariant> variants);
    void setDetailSurfaceMaterials(const std::array<glm::vec3, 256>& materials);
    void setDetailTrees(std::vector<TerrainDetailTree> trees);

    const std::vector<GrassInstance>& instances() const { return instances_; }
    const std::vector<GrassDrawRange>& ranges() const { return ranges_; }
    // Prefixes of a prediction are immutable until its generation changes.
    // A generation becomes active only when its anchor is actually reached.
    std::uint64_t activeGeneration() const { return activeGeneration_; }
    std::uint64_t pendingGeneration() const { return pending_.anchor ? generation_ : 0; }
    std::span<const GrassInstance> pendingInstances() const {
        if (!pending_.anchor) return {};
        return pending_.instances;
    }

private:
    struct Cell {
        std::uint64_t lastUse = 0;
        std::vector<GrassInstance> instances;
        glm::vec3 minimum{0.0f};
        glm::vec3 maximum{0.0f};

        void append(const GrassInstance& instance, float maxWidth);
    };
    using CellCoordinate = std::pair<int, int>;

    void appendCellRows(const TerrainScene& terrain, GrassLod lod, CellCoordinate coordinate,
                        Cell& cell, int beginRow, int endRow) const;
    void scatterTerrainDetails(const TerrainScene& terrain, CellCoordinate coordinate, Cell& cell) const;

    void invalidate();

    GrassCoverMask coverMask_;
    // Engaged with no variants when the scene opts in but its detail textures are unavailable.
    std::optional<std::vector<TerrainDetailVariant>> terrainDetails_;
    std::array<std::vector<std::size_t>, static_cast<std::size_t>(TerrainDetailHabitat::Count)> detailLayers_;
    std::array<glm::vec3, 256> detailMaterials_{}; // Exposed rock or snow, beach sand, and stony ground.
    std::map<CellCoordinate, std::vector<TerrainDetailTree>> detailTrees_;
    std::optional<CellCoordinate> anchor_;
    // An unpublished stream for the next meadow anchor. A prediction may
    // finish early, be abandoned, or be completed synchronously on arrival.
    struct PendingCoverage {
        std::optional<CellCoordinate> anchor;
        std::size_t nextCell = 0;
        Cell partial;
        int nextRow = 0;
        bool ready = false;
        std::vector<GrassInstance> instances;
        std::vector<GrassDrawRange> ranges;
    } pending_;
    glm::vec2 lastCenter_{0};
    std::uint64_t generation_ = 0;
    std::uint64_t activeGeneration_ = 0;
    std::array<std::map<CellCoordinate, Cell>, kGrassLods.size()> cells_;
    std::vector<GrassInstance> instances_;
    std::vector<GrassDrawRange> ranges_;
};

} // namespace VulkCore
