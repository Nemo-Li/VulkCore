#pragma once

#include "vulkcore/Terrain/Grass.hpp"
#include "vulkcore/Terrain/MeadowTrees.hpp"

namespace VulkCore {

// Static shrub geometry uses its own instance range. Rocks and both flower
// meshes address the per-frame stream of terrain-conforming roots instead.
struct MeadowDetailRange {
    std::size_t part;
    TerrainChunkBounds bounds;
    glm::mat4 transform{1.0f};
    MeshInstanceRange streamed{};
};

class MeadowDetails {
public:
    MeshData load(const Meadow& recipe, glm::vec2 spawn);
    void setTrees(std::span<const TerrainDetailTree> trees);
    bool update(const TerrainScene& terrain, glm::vec2 eye);
    bool updateColliders(const TerrainScene& terrain, glm::vec2 player);
    const auto& colliders() const { return colliders_; }
    const auto& instances() const { return instances_; }
    const auto& ranges() const { return ranges_; }

private:
    struct Stone {
        std::size_t part;
        glm::mat4 pose;
        float radius, height;
    };
    struct Flower {
        glm::vec4 root, form;
    };
    struct Tile {
        std::vector<TerrainProp> solids;
        std::vector<MeadowDetailRange> shrubs;
        std::vector<Vertex> instances;
        std::vector<MeadowDetailRange> batches;
    };
    using Key = std::pair<int, int>;
    void scatter(const TerrainScene& terrain, Key key, Tile& tile, bool solidsOnly = false) const;

    std::uint32_t seed_ = 0;
    glm::vec2 origin_{};
    std::vector<Stone> stones_;
    std::vector<Flower> flowers_;
    std::size_t petals_ = 0, discs_ = 0;
    std::vector<MeadowTrees::Shrub> shrubs_;
    std::vector<TerrainDetailTree> trees_;
    std::map<Key, Tile> tiles_;
    std::optional<Key> anchor_, playerAnchor_;
    std::uint64_t collisionRevision_ = 0;
    std::vector<TerrainProp> colliders_;
    std::uint64_t roadRevision_ = 0;
    std::vector<Vertex> instances_;
    std::vector<MeadowDetailRange> ranges_;
};

} // namespace VulkCore
