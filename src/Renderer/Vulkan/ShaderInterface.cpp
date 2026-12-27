#include "ShaderInterface.hpp"

namespace VulkCore::renderer_detail {

const char* shaderStageLabel(ShaderStage stage) {
    switch (stage) {
    case ShaderStage::Vertex:
        return "Vertex shader";
    case ShaderStage::TessellationControl:
        return "Tessellation control";
    case ShaderStage::TessellationEvaluation:
        return "Tessellation evaluation";
    case ShaderStage::Geometry:
        return "Geometry shader";
    case ShaderStage::Fragment:
        return "Fragment shader";
    case ShaderStage::Compute:
        return "Compute shader";
    }
    return "Shader";
}

const char* shaderStageExtension(ShaderStage stage) {
    switch (stage) {
    case ShaderStage::Vertex:
        return ".vert";
    case ShaderStage::TessellationControl:
        return ".tesc";
    case ShaderStage::TessellationEvaluation:
        return ".tese";
    case ShaderStage::Geometry:
        return ".geom";
    case ShaderStage::Fragment:
        return ".frag";
    case ShaderStage::Compute:
        return ".comp";
    }
    return "";
}

VkShaderStageFlagBits vkShaderStage(ShaderStage stage) {
    switch (stage) {
    case ShaderStage::Vertex:
        return VK_SHADER_STAGE_VERTEX_BIT;
    case ShaderStage::TessellationControl:
        return VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT;
    case ShaderStage::TessellationEvaluation:
        return VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT;
    case ShaderStage::Geometry:
        return VK_SHADER_STAGE_GEOMETRY_BIT;
    case ShaderStage::Fragment:
        return VK_SHADER_STAGE_FRAGMENT_BIT;
    case ShaderStage::Compute:
        return VK_SHADER_STAGE_COMPUTE_BIT;
    }
    return VK_SHADER_STAGE_VERTEX_BIT;
}

bool shaderStageForExtension(const std::string& extension, ShaderStage& stage) {
    for (std::size_t index = 0; index < kShaderStageCount; ++index) {
        const auto candidate = static_cast<ShaderStage>(index);
        if (extension == shaderStageExtension(candidate)) {
            stage = candidate;
            return true;
        }
    }
    return false;
}

const char* defaultShaderForStage(ShaderStage stage) {
    switch (stage) {
    case ShaderStage::Vertex:
        return kDefaultVertexShader;
    case ShaderStage::Fragment:
        return kDefaultFragmentShader;
    default:
        return "";
    }
}

} // namespace VulkCore::renderer_detail
