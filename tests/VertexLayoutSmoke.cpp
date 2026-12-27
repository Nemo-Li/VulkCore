#include "vulkcore/Renderer/Vulkan/VertexLayout.hpp"

using namespace VulkCore::Vulkan;

// Freeze the original packed GLM layouts independently of the backend definitions.
template<std::size_t N>
constexpr bool matches(VkVertexInputBindingDescription binding,
                       const std::array<VkVertexInputAttributeDescription, N>& attributes,
                       unsigned stride, std::array<unsigned, N> offsets, std::array<VkFormat, N> formats) {
    if (binding.binding != 0 || binding.inputRate != VK_VERTEX_INPUT_RATE_VERTEX ||
        binding.stride != stride) return false;
    for (std::size_t i = 0; i < N; ++i) {
        const auto& a = attributes[i];
        if (a.binding != 0 || a.location != i || a.offset != offsets[i] || a.format != formats[i])
            return false;
    }
    return true;
}

static_assert(matches(meshBinding, meshAttributes, 96, {0, 12, 24, 32, 48, 64, 80},
    {VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32_SFLOAT,
     VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_SINT,
     VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT}));
static_assert(matches(particleBinding, particleAttributes, 36, {0, 12, 20},
    {VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT}));

int main() {}
