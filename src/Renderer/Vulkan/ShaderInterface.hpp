#pragma once

#include "vulkcore/Renderer/Mesh.hpp"
#include <vulkan/vulkan.h>

namespace VulkCore::renderer_detail {

constexpr std::uint32_t kMaterialImageBindingCount = 11;
constexpr std::uint32_t kSkyCloudFieldsBinding = 12;
constexpr std::uint32_t kSunShadowBinding = 10;
constexpr std::uint32_t kTerrainRoadBinding = 11;
constexpr std::uint32_t kShadowBlendFlag = 1u << 30;
constexpr std::uint32_t kTerrainWaterFlag = 1u << 27;
constexpr std::uint32_t kShadowWaterFlag = 1u << 29;
constexpr std::uint32_t kShadowCutoutFlag = 1u << 28;
constexpr std::uint32_t kTerrainGrassAlbedoBinding = 9;
constexpr std::uint32_t kAlphaMaskBinding = 8;
constexpr std::uint32_t kAlphaTestFlag = 64u;

struct MaterialPushConstants {
    glm::mat4 nodeTransform{1.0f};
    glm::vec4 baseColor;
    std::uint32_t textureFlags = 0;
    float metallic = 0.0f;
    float roughness = 0.5f;
    float opacity = 1.0f;
    glm::vec4 waterFlow{};
    glm::vec4 waterSurface{};
};

// The material pipeline layout is shared by graphics, particle, post-process,
// and optional compute pipelines. Vulkan requires vkCmdPushConstants' stage
// mask to include every stage in the overlapping pipeline-layout range.
constexpr VkShaderStageFlags kMaterialPushConstantStageFlags =
    VK_SHADER_STAGE_VERTEX_BIT |
    VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
    VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT |
    VK_SHADER_STAGE_GEOMETRY_BIT |
    VK_SHADER_STAGE_FRAGMENT_BIT |
    VK_SHADER_STAGE_COMPUTE_BIT;
constexpr std::uint32_t kWaterChunkNodeBase = 0xE4000000u;
#ifdef VULKCORE_OHOS
constexpr bool kWaterRenderingEnabled = false;
constexpr bool kHdrCompositionEnabled = false;
#else
constexpr bool kWaterRenderingEnabled = true;
constexpr bool kHdrCompositionEnabled = true;
#endif
constexpr char kDefaultVertexShader[] = "shader_base.vert";
constexpr char kDefaultFragmentShader[] = "shader_base.frag";

constexpr std::uint32_t kBloomDemoIndex = 5;
const char* shaderStageLabel(ShaderStage stage);
const char* shaderStageExtension(ShaderStage stage);
VkShaderStageFlagBits vkShaderStage(ShaderStage stage);
bool shaderStageForExtension(const std::string& extension, ShaderStage& stage);
const char* defaultShaderForStage(ShaderStage stage);

} // namespace VulkCore::renderer_detail
