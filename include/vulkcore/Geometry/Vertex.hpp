#pragma once

#include <array>
#include <cstdint>

#include <glm/glm.hpp>

namespace VulkCore {

struct Vertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 texCoord;
    glm::vec4 color;
    // Up to four normalized skinning influences. Static meshes leave both
    // fields at zero and therefore continue to use the bind-pose position.
    glm::ivec4 boneIndices{0};
    glm::vec4 boneWeights{0.0f};
    // Terrain vertices store the material map layer in x. Other meshes may use
    // their existing mapping or leave it at zero.
    glm::vec4 terrainMapping{0.0f};
};

inline const std::array<Vertex, 4> kRectangleVertices = {{
    {{-0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
    {{0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
    {{0.5f, 0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 1.0f}},
    {{-0.5f, 0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}, {1.0f, 1.0f, 1.0f, 1.0f}}
}};

inline const std::array<std::uint32_t, 6> kRectangleIndices = {{
    0, 1, 2,
    2, 3, 0
}};

} // namespace VulkCore
