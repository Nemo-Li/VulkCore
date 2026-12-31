#pragma once

#include "vulkcore/Geometry/ParticleVertex.hpp"
#include "vulkcore/Geometry/Vertex.hpp"

#include <array>
#include <cstddef>
#include <vulkan/vulkan.h>

namespace VulkCore::Vulkan {

inline constexpr VkVertexInputBindingDescription meshBinding{
    0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX
};
inline constexpr std::array<VkVertexInputAttributeDescription, 7> meshAttributes{{
    {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
    {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
    {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, texCoord)},
    {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, color)},
    {4, 0, VK_FORMAT_R32G32B32A32_SINT, offsetof(Vertex, boneIndices)},
    {5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, boneWeights)},
    {6, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, terrainMapping)}
}};

// Field meshes have fixed, per-prototype attributes. Bind the same resident
// allocation again at binding 1. No per-frame instance upload is required.
inline constexpr std::array<VkVertexInputBindingDescription, 2> fieldBindings{{
    meshBinding, {1, sizeof(Vertex), VK_VERTEX_INPUT_RATE_INSTANCE}
}};
inline constexpr std::array<VkVertexInputAttributeDescription, 10> fieldAttributes{{
    meshAttributes[0], meshAttributes[1], meshAttributes[2], meshAttributes[3],
    {7, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0},
    {8, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 16},
    {9, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 32},
    {10, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 48},
    {11, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 64},
    meshAttributes[6] // Per-vertex ground profile for cut rocks. Zero for intact prototypes.
}};
static_assert(sizeof(Vertex) >= 80);

inline constexpr VkVertexInputBindingDescription particleBinding{
    0, sizeof(ParticleVertex), VK_VERTEX_INPUT_RATE_VERTEX
};
inline constexpr std::array<VkVertexInputAttributeDescription, 3> particleAttributes{{
    {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ParticleVertex, position)},
    {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ParticleVertex, texCoord)},
    {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(ParticleVertex, color)}
}};

} // namespace VulkCore::Vulkan
