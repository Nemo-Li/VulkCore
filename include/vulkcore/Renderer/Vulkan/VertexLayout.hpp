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

inline constexpr VkVertexInputBindingDescription particleBinding{
    0, sizeof(ParticleVertex), VK_VERTEX_INPUT_RATE_VERTEX
};
inline constexpr std::array<VkVertexInputAttributeDescription, 3> particleAttributes{{
    {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(ParticleVertex, position)},
    {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ParticleVertex, texCoord)},
    {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(ParticleVertex, color)}
}};

} // namespace VulkCore::Vulkan
