#pragma once

#include "vulkcore/Terrain/Grass.hpp"
#include "vulkcore/Terrain/MeadowTrees.hpp"
#include <set>

namespace VulkCore {

// Shrubs use resident geometry. The other layers share the streamed instance buffer.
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
    void cutStone(glm::vec3 foot);
    void restoreStones();
    const auto& driftSurface() const { return driftSurface_; }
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
    struct Butterfly {
        float seed;
        glm::vec4 way;
        std::vector<glm::vec4> glints;
    };
    struct Tile {
        std::vector<TerrainProp> solids;
        std::vector<MeadowDetailRange> shrubs;
        std::vector<Vertex> instances;
        std::vector<MeadowDetailRange> batches;
    };
    using Key = std::pair<int, int>;
    void scatter(const TerrainScene& terrain, Key key, Tile& tile, bool solidsOnly = false) const;

    void appendAir(const TerrainScene& terrain, glm::vec2 center);
    std::uint32_t seed_ = 0;
    glm::vec2 origin_{};
    std::vector<Stone> stones_;
    std::set<std::size_t> rockParts_;
    std::vector<Flower> flowers_;
    std::size_t petals_ = 0, discs_ = 0, wings_ = 0, glints_ = 0, flock_ = 0, drift_ = 0;
    std::map<std::size_t, Butterfly> visitors_; // source flower index -> its butterfly and trail
    std::vector<Vertex> birds_, particles_;
    std::array<glm::vec4, 21> driftSurface_{};
    std::vector<MeadowTrees::Shrub> shrubs_;
    std::vector<TerrainDetailTree> trees_;
    std::map<Key, Tile> tiles_;
    std::optional<Key> anchor_, playerAnchor_;
    std::uint64_t collisionRevision_ = 0;
    std::vector<TerrainProp> colliders_;
    std::set<std::array<float, 3>> cutStones_;
    std::uint64_t roadRevision_ = 0;
    std::vector<Vertex> instances_;
    std::vector<MeadowDetailRange> ranges_;
};

} // namespace VulkCore
