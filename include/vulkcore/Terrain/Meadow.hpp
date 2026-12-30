#pragma once

#include "vulkcore/Renderer/Mesh.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

namespace VulkCore {

// A meadow is a recipe for a regular terrain and a set of reusable static meshes.
// Nothing is retained by the renderer after a different scene is opened.
struct Meadow {
    std::uint32_t seed;
    float trailWidth;
    float hillHeight;
    int groves;
    float openingPitchDegrees;
    float openingYawDegrees = 0;
    std::filesystem::path directory;
    EmbeddedTextureData cover;

    static Meadow readSettings(const std::filesystem::path& file);
    static Meadow read(const std::filesystem::path& file);
    float trailOffset(glm::vec2 p) const;
    float trailEdge(glm::vec2 p) const; // negative inside the paths and clearing
    float height(glm::vec2 p) const;
    glm::u8vec4 grass(glm::vec2 p) const; // height, sRGB
    glm::vec3 coverAt(glm::vec2 p) const;

    struct Model {
        MeshData mesh;
        std::vector<glm::mat4> instances;
        std::uint32_t solidIndices = 0; // prefix of the finest LOD, before leaves and branches
    };
    MeshData detailPrototypes() const;
    std::vector<Model> populate(const TerrainScene& terrain) const;
    static void appendColliders(TerrainMeshData& geometry, std::span<const Model> models);
};

} // namespace VulkCore
