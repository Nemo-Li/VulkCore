#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "ShaderInterface.hpp"
#include "../HdrComposition.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <iostream>
#include <stdexcept>
#include "vulkcore/Renderer/Vulkan/VertexLayout.hpp"
#include "vulkcore/Utils/FileUtils.hpp"
#include <sstream>

namespace VulkCore {
using namespace renderer_detail;

void VulkanRenderer::createDescriptorSetLayout() {
    std::array<VkDescriptorSetLayoutBinding, 2 + kMaterialImageBindingCount> bindings{};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags =
        VK_SHADER_STAGE_VERTEX_BIT |
        VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
        VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT |
        VK_SHADER_STAGE_GEOMETRY_BIT |
        VK_SHADER_STAGE_FRAGMENT_BIT |
        VK_SHADER_STAGE_COMPUTE_BIT;

    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags =
        VK_SHADER_STAGE_VERTEX_BIT |
        VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
        VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT |
        VK_SHADER_STAGE_GEOMETRY_BIT |
        VK_SHADER_STAGE_FRAGMENT_BIT |
        VK_SHADER_STAGE_COMPUTE_BIT;

    bindings[2].binding = 2;
    bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[2].descriptorCount = 1;
    bindings[2].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    bindings[3].binding = 3;
    bindings[3].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[3].descriptorCount = 1;
    bindings[3].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    bindings[4].binding = 4;
    bindings[4].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[4].descriptorCount = 1;
    bindings[4].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    bindings[5].binding = 5;
    bindings[5].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[5].descriptorCount = 1;
    bindings[5].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    bindings[6].binding = 6;
    bindings[6].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[6].descriptorCount = 1;
    bindings[6].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    bindings[7] = bindings[6];
    bindings[7].binding = 7;
    bindings[kAlphaMaskBinding] = bindings[6];
    bindings[kAlphaMaskBinding].binding = kAlphaMaskBinding;
    bindings[kTerrainGrassAlbedoBinding] = bindings[6];
    bindings[kTerrainGrassAlbedoBinding].binding = kTerrainGrassAlbedoBinding;
    bindings[kTerrainGrassAlbedoBinding].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
    bindings[kSunShadowBinding] = bindings[6];
    bindings[kSunShadowBinding].binding = kSunShadowBinding;
    bindings[kTerrainRoadBinding] = {kTerrainRoadBinding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    bindings[kSkyCloudFieldsBinding] = bindings[6];
    bindings[kSkyCloudFieldsBinding].binding = kSkyCloudFieldsBinding;

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
    layoutInfo.pBindings = bindings.data();

    if (vkCreateDescriptorSetLayout(
            frames.context_->device(),
            &layoutInfo,
            nullptr,
            &descriptorSetLayout_
        ) != VK_SUCCESS) {
        throw std::runtime_error("failed to create descriptor set layout!");
    }
}

void VulkanRenderer::discoverShaderBinaries() {
    for (auto& shaders : availableShaders_) {
        shaders.clear();
    }

    const std::filesystem::path shaderDirectory(kShaderBinaryDirectory);
    if (!std::filesystem::exists(shaderDirectory)) {
        throw std::runtime_error("shader binary directory does not exist: " + shaderDirectory.string());
    }

    for (const auto& entry : std::filesystem::directory_iterator(shaderDirectory)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".spv") {
            continue;
        }

        std::string shaderName = entry.path().filename().string();
        constexpr std::string_view kSpirvSuffix = ".spv";
        if (!shaderName.ends_with(kSpirvSuffix)) {
            continue;
        }
        shaderName.erase(shaderName.size() - kSpirvSuffix.size());

        ShaderStage stage = ShaderStage::Vertex;
        if (!shaderStageForExtension(std::filesystem::path(shaderName).extension().string(), stage)) {
            continue;
        }
        // Full-screen demo shaders use a different vertex interface and are
        // owned by the post-process pipeline, not by mesh materials.
        if (shaderName.starts_with("sun_caster_") || shaderName == "meadow_instanced.vert" ||
            shaderName == "shader_fullscreen.vert" ||
            shaderName == "shader_postprocess.vert" ||
            shaderName == "shader_postprocess.frag" ||
            shaderName == "shader_hdr_composite.vert" ||
            shaderName == "shader_hdr_composite.frag" ||
            shaderName == "shader_skybox.vert" ||
            shaderName == "shader_skybox.frag" ||
            shaderName == "shader_grass_cull.comp" || shaderName == "shader_skinning.comp") {
            continue;
        }
        availableShaders_[static_cast<std::size_t>(stage)].push_back(std::move(shaderName));
    }

    for (auto& shaders : availableShaders_) {
        std::sort(shaders.begin(), shaders.end());
    }
}

VkShaderModule VulkanRenderer::shaderModule(const std::string& shaderName) {
    const auto existing = shaderModules_.find(shaderName);
    if (existing != shaderModules_.end()) {
        return existing->second;
    }

    const std::filesystem::path shaderPath =
        std::filesystem::path(kShaderBinaryDirectory) / (shaderName + ".spv");
    const VkShaderModule module = createShaderModule(readBinaryFile(shaderPath));
    shaderModules_.emplace(shaderName, module);
    return module;
}

std::string VulkanRenderer::graphicsPipelineKey(
    const ShaderConfiguration& configuration,
    const MaterialData& material, bool hdr, VkCullModeFlags cullMode
) const {
    std::string key;
    for (const ShaderStage stage : {
             ShaderStage::Vertex,
             ShaderStage::TessellationControl,
             ShaderStage::TessellationEvaluation,
             ShaderStage::Geometry,
             ShaderStage::Fragment
         }) {
        key += configuration.shader(stage);
        key += '\n';
    }
    key += "blend=" + std::to_string(static_cast<int>(material.blendMode));
    key += ";depthWrite=" + std::to_string(material.depthWrite ? 1 : 0);
    key += ";cull=" + std::to_string(cullMode);
    key += ";lessEqual=" + std::to_string(material.depthLessEqual);
    key += ";hdr=" + std::to_string(hdr);
    if (configuration.shader(ShaderStage::Vertex) == kGrassVertexShader ||
        configuration.shader(ShaderStage::Fragment) == "shader_terrain.frag") {
        key += usesRoadMesh ? ";roadMesh" : ";roadBrush";
    }
    return key;
}

VkPipeline VulkanRenderer::createMaterialGraphicsPipeline(
    const ShaderConfiguration& configuration,
    const MaterialData& material,
    VkRenderPass pass,
    VkCullModeFlags cullMode, bool paintedVariant
) {
    const bool hasTessellationControl =
        !configuration.shader(ShaderStage::TessellationControl).empty();
    const bool hasTessellationEvaluation =
        !configuration.shader(ShaderStage::TessellationEvaluation).empty();
    if (hasTessellationControl != hasTessellationEvaluation) {
        throw std::runtime_error(
            "tessellation control and evaluation shaders must be configured together"
        );
    }
    const bool isWaterShader = isWaterShaderConfiguration(configuration);
    const bool shadow = pass == targets.sunShadowRenderPass_;
    const bool shared = targets.hdrComposition_ && pass == targets.hdrComposition_->sharedPass();
    const auto casterFragment = [&]() -> std::string {
        const auto& fragment = configuration.shader(ShaderStage::Fragment);
        if (fragment == "field_foliage.frag") return "sun_caster_foliage.frag";
        for (const std::string_view name : {"grass", "grid", "surface_wipe", "tornado", "uv_ribbon"}) {
            if (fragment == "shader_" + std::string(name) + ".frag") {
                return "sun_caster_" + std::string(name) + ".frag";
            }
        }
        return (isWaterShader || isTransparentMaterial(material) || material.alphaCutoff >= 0.0f)
            ? "sun_caster_mesh.frag" : "";
    };

    const std::array<ShaderStage, 5> graphicsStages = {
        ShaderStage::Vertex,
        ShaderStage::TessellationControl,
        ShaderStage::TessellationEvaluation,
        ShaderStage::Geometry,
        ShaderStage::Fragment
    };
    std::vector<VkPipelineShaderStageCreateInfo> shaderStages;
    shaderStages.reserve(graphicsStages.size());
    
    // Grass vertex programs also carry the legacy road-brush switch at ID 0.
    const VkBool32 flags[] = {static_cast<VkBool32>(!usesRoadMesh), VK_TRUE};
    constexpr VkSpecializationMapEntry entries[] = {
        {0, 0, sizeof(VkBool32)}, {1, sizeof(VkBool32), sizeof(VkBool32)}
    };
    const VkSpecializationInfo grassVertex{paintedVariant ? 2u : 1u, entries, sizeof(flags), flags};
    const VkSpecializationInfo paintedFragment{1, entries + 1, sizeof(flags), flags};
    for (const ShaderStage stage : graphicsStages) {
        const bool casterStage = shadow && stage == ShaderStage::Fragment;
        std::string shaderName = casterStage ? casterFragment() : configuration.shader(stage);
        if (!casterStage && shaderName.empty()) {
            shaderName = defaultShaderForStage(stage);
        }
        if (shaderName.empty()) {
            continue;
        }

        const auto& stageShaders = availableShaders_[static_cast<std::size_t>(stage)];
        if (!casterStage && std::find(stageShaders.begin(), stageShaders.end(), shaderName) == stageShaders.end()) {
            throw std::runtime_error(
                std::string("shader is not available for ") + shaderStageLabel(stage) + ": " + shaderName
            );
        }

        VkPipelineShaderStageCreateInfo stageInfo{};
        stageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stageInfo.stage = vkShaderStage(stage);
        if (legacyTerrain && shaderName == "shader_terrain.frag" && !usesRoadMesh) {
            shaderName = "legacy/shader_terrain.frag";
        }
        if (shared && stage == ShaderStage::Fragment) shaderName = "snapshot/" + shaderName;
        stageInfo.module = shaderModule(shaderName);
        stageInfo.pName = "main";
        if (shaderName == kGrassVertexShader && (usesRoadMesh || paintedVariant)) {
            stageInfo.pSpecializationInfo = &grassVertex;
        } else if (paintedVariant && stage == ShaderStage::Fragment) {
            stageInfo.pSpecializationInfo = &paintedFragment;
        }
        shaderStages.push_back(stageInfo);
    }

    auto bindingDescription = Vulkan::meshBinding;
    const auto attributeDescriptions = Vulkan::meshAttributes;

    const bool instancedGrass = configuration.shader(ShaderStage::Vertex).starts_with("shader_grass");
    const std::array<VkVertexInputAttributeDescription, 4> grassAttributes{{
        {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GrassInstance, rootHeight)},
        {1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GrassInstance, normalWidth)},
        {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(GrassInstance, motion)},
        {3, 0, VK_FORMAT_R16G16B16A16_UNORM, offsetof(GrassInstance, mapColor)}
    }};
    if (instancedGrass) {
        bindingDescription = {0, sizeof(GrassInstance), VK_VERTEX_INPUT_RATE_INSTANCE};
    }

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = 1;
    vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
    vertexInputInfo.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(
        configuration.shader(ShaderStage::Vertex) == "shader_grass_meadow.vert" ? 1 :
        instancedGrass ? grassAttributes.size() : attributeDescriptions.size()
    );
    vertexInputInfo.pVertexAttributeDescriptions = instancedGrass
        ? grassAttributes.data() : attributeDescriptions.data();
    if (configuration.shader(ShaderStage::Vertex).starts_with("field_")) {
        vertexInputInfo.vertexBindingDescriptionCount = static_cast<uint32_t>(Vulkan::fieldBindings.size());
        vertexInputInfo.pVertexBindingDescriptions = Vulkan::fieldBindings.data();
        vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(Vulkan::fieldAttributes.size());
        vertexInputInfo.pVertexAttributeDescriptions = Vulkan::fieldAttributes.data();
    }

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = hasTessellationControl
        ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST
        : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = cullMode;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = shadow;
    rasterizer.depthBiasConstantFactor = 0.85f;
    rasterizer.depthBiasSlopeFactor = 0.90f;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = shadow || (!isWaterShader && material.depthWrite);
    depthStencil.depthCompareOp = !shadow && material.depthLessEqual ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_LESS;
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT |
        VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT |
        VK_COLOR_COMPONENT_A_BIT;
    const bool enableBlend = isWaterShader || isTransparentMaterial(material);
    colorBlendAttachment.blendEnable = enableBlend ? VK_TRUE : VK_FALSE;
    // Drift combines premultiplied leaves with zero-alpha luminous pollen.
    // Multiplying its output by alpha again would erase the pollen and glints.
    const auto& fragment = configuration.shader(ShaderStage::Fragment);
    const bool premultiplied = fragment == "field_drift.frag" || fragment == "field_glints.frag";
    colorBlendAttachment.srcColorBlendFactor = premultiplied ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
    colorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    if (material.blendMode == MaterialData::BlendMode::Additive) {
        colorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
    } else if (material.blendMode == MaterialData::BlendMode::Multiply) {
        colorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
        colorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
    }
    colorBlendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
    colorBlendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    colorBlendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    colorBlendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.logicOp = VK_LOGIC_OP_COPY;
    const std::array blendAttachments{colorBlendAttachment, colorBlendAttachment};
    colorBlending.attachmentCount = shared ? 2u : 1u;
    colorBlending.pAttachments = blendAttachments.data();

    const std::vector<VkDynamicState> dynamicStates = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamicState.pDynamicStates = dynamicStates.data();

    if (shadow) {
        colorBlending.attachmentCount = 0;
        colorBlending.pAttachments = nullptr;
    }
    VkPipelineTessellationStateCreateInfo tessellationState{};
    tessellationState.sType = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO;
    tessellationState.patchControlPoints = 3;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = static_cast<uint32_t>(shaderStages.size());
    pipelineInfo.pStages = shaderStages.data();
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pTessellationState = hasTessellationControl ? &tessellationState : nullptr;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = pipelineLayout_;
    pipelineInfo.renderPass = pass;
    pipelineInfo.subpass = 0;

    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(
            frames.context_->device(),
            VK_NULL_HANDLE,
            1,
            &pipelineInfo,
            nullptr,
            &pipeline
        ) != VK_SUCCESS) {
        throw std::runtime_error("failed to create node graphics pipeline");
    }
    return pipeline;
}

VkPipeline VulkanRenderer::graphicsPipelineForMaterial(
    const MaterialData& material, bool hdr, VkCullModeFlags cullMode, bool paintedBlades
) {
    const bool isDefaultState = material.blendMode == MaterialData::BlendMode::Opaque &&
        material.depthWrite && !material.depthLessEqual &&
        cullMode == VK_CULL_MODE_BACK_BIT && !isTransparentMaterial(material);
    if (!hdr && !material.shaderConfiguration.hasGraphicsOverride() && isDefaultState) {
        return graphicsPipeline_;
    }

    auto key = graphicsPipelineKey(material.shaderConfiguration, material, hdr, cullMode);
    if (paintedBlades) key += ";paintedBlades";
    if (const auto existing = nodeGraphicsPipelines_.find(key); existing != nodeGraphicsPipelines_.end()) {
        return existing->second;
    }
    const bool instancedGrass = material.shaderConfiguration.shader(ShaderStage::Vertex).starts_with("shader_grass");
    if (failedNodeGraphicsPipelineKeys_.contains(key)) {
        if (paintedBlades) return graphicsPipelineForMaterial(material, hdr, cullMode);
        return hdr || instancedGrass ? VK_NULL_HANDLE : graphicsPipeline_;
    }

    const VkRenderPass pass = hdr ? targets.hdrComposition_->geometryPass() : targets.renderPass_;
    try {
        const VkPipeline pipeline = createMaterialGraphicsPipeline(
            material.shaderConfiguration, material, pass, cullMode, paintedBlades
        );
        nodeGraphicsPipelines_.emplace(key, pipeline);
        return pipeline;
    } catch (const std::exception& error) {
        failedNodeGraphicsPipelineKeys_.insert(key);
        std::cerr << "warning: material '" << material.name
                  << "' shader pipeline failed: " << error.what() << '\n';
        if (paintedBlades) return graphicsPipelineForMaterial(material, hdr, cullMode);
        if (instancedGrass) return VK_NULL_HANDLE;
        if (!hdr) return graphicsPipeline_;
        const VkPipeline fallback = createMaterialGraphicsPipeline({}, material, pass, cullMode);
        nodeGraphicsPipelines_.emplace(key, fallback);
        return fallback;
    }
}

VkPipeline VulkanRenderer::sharedSnapshotPipeline(const MaterialData& material, bool paintedTerrain) {
    const auto& config = material.shaderConfiguration;
    const auto& fragment = config.shader(ShaderStage::Fragment);
    if (!material.depthWrite || isTransparentMaterial(material) ||
        (!fragment.empty() && fragment != kDefaultFragmentShader && fragment != "shader_terrain.frag"))
        return VK_NULL_HANDLE;
    const auto cull = material.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
    const bool painted = paintedTerrain && fragment == "shader_terrain.frag";
    auto key = graphicsPipelineKey(config, material, true, cull) + ";sharedSnapshot";
    if (painted) key += ";paintedTerrain";
    if (const auto found = nodeGraphicsPipelines_.find(key); found != nodeGraphicsPipelines_.end())
        return found->second;
    try {
        const auto pipeline = createMaterialGraphicsPipeline(config, material, targets.hdrComposition_->sharedPass(), cull, painted);
        nodeGraphicsPipelines_.emplace(std::move(key), pipeline);
        return pipeline;
    } catch (const std::runtime_error& error) {
        sharedSnapshotEnabled_ = false;
        std::cerr << "Using independent opaque passes: " << error.what() << '\n';
        return VK_NULL_HANDLE;
    }
}

VkPipeline VulkanRenderer::sunShadowPipelineForMaterial(const MaterialData& material) {
    auto key = graphicsPipelineKey(material.shaderConfiguration, material, false, VK_CULL_MODE_NONE) +
        ";sunCaster;cutout=" + std::to_string(material.alphaCutoff >= 0.0f) +
        ";transparent=" + std::to_string(isTransparentMaterial(material));
    if (const auto existing = nodeGraphicsPipelines_.find(key); existing != nodeGraphicsPipelines_.end()) {
        return existing->second;
    }
    if (failedNodeGraphicsPipelineKeys_.contains(key)) return VK_NULL_HANDLE;
    try {
        const VkPipeline pipeline = createMaterialGraphicsPipeline(material.shaderConfiguration, material,
            targets.sunShadowRenderPass_, VK_CULL_MODE_NONE);
        nodeGraphicsPipelines_.emplace(key, pipeline);
        return pipeline;
    } catch (const std::exception& error) {
        failedNodeGraphicsPipelineKeys_.insert(key);
        std::cerr << "warning: sun shadow pipeline for '" << material.name << "': " << error.what() << '\n';
        return VK_NULL_HANDLE;
    }
}

VkPipeline VulkanRenderer::computePipelineForMaterial(const MaterialData& material) {
    const std::string& computeShaderName = material.shaderConfiguration.shader(ShaderStage::Compute);
    if (computeShaderName.empty()) {
        return VK_NULL_HANDLE;
    }
    const auto existing = nodeComputePipelines_.find(computeShaderName);
    if (existing != nodeComputePipelines_.end()) {
        return existing->second;
    }
    if (failedNodeComputePipelineKeys_.contains(computeShaderName)) {
        return VK_NULL_HANDLE;
    }

    try {
        const auto& computeShaders = availableShaders_[static_cast<std::size_t>(ShaderStage::Compute)];
        if (std::find(computeShaders.begin(), computeShaders.end(), computeShaderName) == computeShaders.end()) {
            throw std::runtime_error("compute shader is not available: " + computeShaderName);
        }

        VkPipelineShaderStageCreateInfo stageInfo{};
        stageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stageInfo.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        stageInfo.module = shaderModule(computeShaderName);
        stageInfo.pName = "main";

        VkComputePipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pipelineInfo.stage = stageInfo;
        pipelineInfo.layout = pipelineLayout_;

        VkPipeline pipeline = VK_NULL_HANDLE;
        if (vkCreateComputePipelines(
                frames.context_->device(),
                VK_NULL_HANDLE,
                1,
                &pipelineInfo,
                nullptr,
                &pipeline
            ) != VK_SUCCESS) {
            throw std::runtime_error("failed to create node compute pipeline");
        }
        nodeComputePipelines_.emplace(computeShaderName, pipeline);
        return pipeline;
    } catch (const std::exception& error) {
        failedNodeComputePipelineKeys_.insert(computeShaderName);
        std::cerr << "warning: material '" << material.name
                  << "' compute shader pipeline failed: " << error.what() << '\n';
        return VK_NULL_HANDLE;
    }
}

void VulkanRenderer::createGraphicsPipeline() {
    discoverShaderBinaries();

    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutInfo.setLayoutCount = 1;
    pipelineLayoutInfo.pSetLayouts = &descriptorSetLayout_;
    VkPushConstantRange pushConstantRange{};
    pushConstantRange.stageFlags = kMaterialPushConstantStageFlags;
    pushConstantRange.offset = 0;
    pushConstantRange.size = sizeof(MaterialPushConstants);
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &pushConstantRange;
    if (vkCreatePipelineLayout(frames.context_->device(), &pipelineLayoutInfo, nullptr, &pipelineLayout_) != VK_SUCCESS) {
        throw std::runtime_error("failed to create pipeline layout!");
    }

    graphicsPipeline_ = createMaterialGraphicsPipeline({}, {}, targets.renderPass_, VK_CULL_MODE_BACK_BIT);
}

void VulkanRenderer::createParticlePipelines() {
    particleAlphaPipeline_ = createParticlePipeline(false, targets.renderPass_);
    particleAdditivePipeline_ = createParticlePipeline(true, targets.renderPass_);
    if (targets.sunShadowRenderPass_) targets.sunShadowParticlePipeline_ = createParticlePipeline(false, targets.sunShadowRenderPass_);
}

void VulkanRenderer::createGrassComputePipeline() {
    grassComputeEnabled_ = false;
    if (!frames.context_->graphicsQueueSupportsCompute()) {
        return;
    }

    try {
        const VkShaderModule computeModule = shaderModule("shader_grass_cull.comp");

        std::array<VkDescriptorSetLayoutBinding, 4> bindings{};
        for (std::uint32_t i = 0; i < 3; ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        bindings[3].binding = 3;
        bindings[3].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        bindings[3].descriptorCount = 1;
        bindings[3].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

        VkDescriptorSetLayoutCreateInfo layoutInfo{};
        layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        layoutInfo.bindingCount = static_cast<std::uint32_t>(bindings.size());
        layoutInfo.pBindings = bindings.data();
        if (vkCreateDescriptorSetLayout(
                frames.context_->device(), &layoutInfo, nullptr, &grassCullDescriptorSetLayout_
            ) != VK_SUCCESS) {
            throw std::runtime_error("failed to create grass compute descriptor set layout");
        }

        VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
        pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pipelineLayoutInfo.setLayoutCount = 1;
        pipelineLayoutInfo.pSetLayouts = &grassCullDescriptorSetLayout_;
        if (vkCreatePipelineLayout(
                frames.context_->device(), &pipelineLayoutInfo, nullptr, &grassCullPipelineLayout_
            ) != VK_SUCCESS) {
            throw std::runtime_error("failed to create grass compute pipeline layout");
        }

        VkPipelineShaderStageCreateInfo stageInfo{};
        stageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stageInfo.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        stageInfo.module = computeModule;
        stageInfo.pName = "main";

        VkComputePipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        pipelineInfo.stage = stageInfo;
        pipelineInfo.layout = grassCullPipelineLayout_;
        if (vkCreateComputePipelines(
                frames.context_->device(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &grassCullPipeline_
            ) != VK_SUCCESS) {
            throw std::runtime_error("failed to create grass compute culling pipeline");
        }

        const std::array<VkDescriptorPoolSize, 2> poolSizes{{
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3u * kMaxFramesInFlight},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kMaxFramesInFlight},
        }};
        VkDescriptorPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.poolSizeCount = static_cast<std::uint32_t>(poolSizes.size());
        poolInfo.pPoolSizes = poolSizes.data();
        poolInfo.maxSets = kMaxFramesInFlight;
        if (vkCreateDescriptorPool(
                frames.context_->device(), &poolInfo, nullptr, &grassCullDescriptorPool_
            ) != VK_SUCCESS) {
            throw std::runtime_error("failed to create grass compute descriptor pool");
        }

        std::array<VkDescriptorSetLayout, kMaxFramesInFlight> layouts{};
        layouts.fill(grassCullDescriptorSetLayout_);
        std::array<VkDescriptorSet, kMaxFramesInFlight> sets{};
        VkDescriptorSetAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool = grassCullDescriptorPool_;
        allocInfo.descriptorSetCount = kMaxFramesInFlight;
        allocInfo.pSetLayouts = layouts.data();
        if (vkAllocateDescriptorSets(frames.context_->device(), &allocInfo, sets.data()) != VK_SUCCESS) {
            throw std::runtime_error("failed to allocate grass compute descriptor sets");
        }

        constexpr VkDeviceSize indirectBytes =
            sizeof(VkDrawIndexedIndirectCommand) * kGrassLodSlotCount;
        constexpr VkMemoryPropertyFlags hostMemory =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
            auto& frame = uploads.grassFrameBuffers_[i];
            frame.cullDescriptorSet = sets[i];
            frame.indirect = std::make_unique<Buffer>(
                *frames.context_,
                indirectBytes,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
            );
            frame.cullUniform = std::make_unique<Buffer>(
                *frames.context_,
                sizeof(UploadCache::GrassCullUniforms),
                VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                hostMemory
            );
        }

        grassComputeEnabled_ = true;
    } catch (const std::exception& error) {
        destroyGrassComputeResources();
        std::cerr << "warning: grass GPU compute culling disabled, falling back to CPU draw: "
                  << error.what() << '\n';
    }
}

void VulkanRenderer::destroyGrassComputeResources() {
    uploads.grassIndirectReadbackBuffer_.reset();
    for (auto& frame : uploads.grassFrameBuffers_) {
        frame.source.reset();
        frame.compacted.reset();
        frame.staging.reset();
        frame.indirect.reset();
        frame.cullUniform.reset();
        frame.cullDescriptorSet = VK_NULL_HANDLE;
        frame.stagedRevision = 0;
        frame.uploadedRevision = 0;
        frame.pendingUploadBytes = 0;
        frame.totalInstances = 0;
        frame.lodSpans = {};
        frame.lodSpansContiguous = false;
        frame.lastFrameComputeActive = false;
        frame.lastFrameActiveLods = {};
        frame.lastFrameIndirectDrawCalls = 0;
    }
    if (frames.context_ && frames.context_->device() != VK_NULL_HANDLE) {
        if (grassCullPipeline_ != VK_NULL_HANDLE) {
            vkDestroyPipeline(frames.context_->device(), grassCullPipeline_, nullptr);
        }
        if (grassCullPipelineLayout_ != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(frames.context_->device(), grassCullPipelineLayout_, nullptr);
        }
        if (grassCullDescriptorPool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(frames.context_->device(), grassCullDescriptorPool_, nullptr);
        }
        if (grassCullDescriptorSetLayout_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(frames.context_->device(), grassCullDescriptorSetLayout_, nullptr);
        }
    }
    grassCullPipeline_ = VK_NULL_HANDLE;
    grassCullPipelineLayout_ = VK_NULL_HANDLE;
    grassCullDescriptorPool_ = VK_NULL_HANDLE;
    grassCullDescriptorSetLayout_ = VK_NULL_HANDLE;
    grassComputeEnabled_ = false;
}

void VulkanRenderer::updateGrassCullDescriptorSet(std::uint32_t frameIndex) {
    if (!grassComputeEnabled_ || frameIndex >= uploads.grassFrameBuffers_.size()) return;
    const auto& frame = uploads.grassFrameBuffers_[frameIndex];
    if (frame.cullDescriptorSet == VK_NULL_HANDLE || !frame.source || !frame.compacted ||
        !frame.indirect || !frame.cullUniform) {
        return;
    }

    const VkDescriptorBufferInfo srcInfo{frame.source->handle(), 0, frame.source->size()};
    const VkDescriptorBufferInfo dstInfo{frame.compacted->handle(), 0, frame.compacted->size()};
    const VkDescriptorBufferInfo indirectInfo{frame.indirect->handle(), 0, frame.indirect->size()};
    const VkDescriptorBufferInfo uniformInfo{frame.cullUniform->handle(), 0, frame.cullUniform->size()};

    std::array<VkWriteDescriptorSet, 4> writes{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = frame.cullDescriptorSet;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[0].pBufferInfo = &srcInfo;

    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = frame.cullDescriptorSet;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[1].pBufferInfo = &dstInfo;

    writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[2].dstSet = frame.cullDescriptorSet;
    writes[2].dstBinding = 2;
    writes[2].descriptorCount = 1;
    writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[2].pBufferInfo = &indirectInfo;

    writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[3].dstSet = frame.cullDescriptorSet;
    writes[3].dstBinding = 3;
    writes[3].descriptorCount = 1;
    writes[3].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[3].pBufferInfo = &uniformInfo;

    vkUpdateDescriptorSets(
        frames.context_->device(), static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr
    );
}

void VulkanRenderer::createPostProcessPipeline() {
    VkPipelineShaderStageCreateInfo vertexStage{};
    vertexStage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vertexStage.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertexStage.module = shaderModule("shader_postprocess.vert");
    vertexStage.pName = "main";

    VkPipelineShaderStageCreateInfo fragmentStage{};
    fragmentStage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    fragmentStage.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    fragmentStage.module = shaderModule("shader_postprocess.frag");
    fragmentStage.pName = "main";
    const std::array<VkPipelineShaderStageCreateInfo, 2> stages = {
        vertexStage,
        fragmentStage
    };

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_FALSE;
    depthStencil.depthWriteEnable = VK_FALSE;
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;

    const std::array<VkDynamicState, 2> dynamicStates = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size());
    dynamicState.pDynamicStates = dynamicStates.data();

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = static_cast<std::uint32_t>(stages.size());
    pipelineInfo.pStages = stages.data();
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = pipelineLayout_;
    pipelineInfo.renderPass = targets.renderPass_;
    pipelineInfo.subpass = 0;

    if (vkCreateGraphicsPipelines(
            frames.context_->device(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr,
            &postProcessPipeline_
        ) != VK_SUCCESS) {
        throw std::runtime_error("failed to create post-process graphics pipeline");
    }
}

VkPipeline VulkanRenderer::createSkyboxPipeline(VkRenderPass pass) {
    VkPipelineShaderStageCreateInfo vertexStage{};
    vertexStage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vertexStage.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertexStage.module = shaderModule("shader_skybox.vert");
    vertexStage.pName = "main";

    VkPipelineShaderStageCreateInfo fragmentStage{};
    fragmentStage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    fragmentStage.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    fragmentStage.module = shaderModule("shader_skybox.frag");
    fragmentStage.pName = "main";
    const std::array<VkPipelineShaderStageCreateInfo, 2> stages = {
        vertexStage,
        fragmentStage
    };

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_FALSE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_EQUAL;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;

    const std::array<VkDynamicState, 2> dynamicStates = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size());
    dynamicState.pDynamicStates = dynamicStates.data();

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = static_cast<std::uint32_t>(stages.size());
    pipelineInfo.pStages = stages.data();
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = pipelineLayout_;
    pipelineInfo.renderPass = pass;
    pipelineInfo.subpass = 0;

    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(
            frames.context_->device(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr,
            &pipeline
        ) != VK_SUCCESS) {
        throw std::runtime_error("failed to create skybox graphics pipeline");
    }
    return pipeline;
}

VkPipeline VulkanRenderer::createParticlePipeline(bool additiveBlending, VkRenderPass pass) {
    const bool shadow = pass == targets.sunShadowRenderPass_;
    VkPipelineShaderStageCreateInfo vertexStage{};
    vertexStage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vertexStage.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertexStage.module = shaderModule("shader_particle.vert");
    vertexStage.pName = "main";

    VkPipelineShaderStageCreateInfo fragmentStage{};
    fragmentStage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    fragmentStage.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    fragmentStage.module = shaderModule(shadow ? "sun_caster_particle.frag" : "shader_particle.frag");
    fragmentStage.pName = "main";
    const std::array<VkPipelineShaderStageCreateInfo, 2> shaderStages = {
        vertexStage,
        fragmentStage
    };

    const VkVertexInputBindingDescription bindingDescription =
        Vulkan::particleBinding;
    const auto attributeDescriptions = Vulkan::particleAttributes;
    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = 1;
    vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
    vertexInputInfo.vertexAttributeDescriptionCount =
        static_cast<std::uint32_t>(attributeDescriptions.size());
    vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_FALSE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = shadow;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.blendEnable = VK_TRUE;
    colorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    colorBlendAttachment.dstColorBlendFactor = additiveBlending
        ? VK_BLEND_FACTOR_ONE
        : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    colorBlendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
    colorBlendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    colorBlendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    colorBlendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
    colorBlendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT |
        VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT |
        VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.attachmentCount = shadow ? 0u : 1u;
    colorBlending.pAttachments = shadow ? nullptr : &colorBlendAttachment;

    const std::array<VkDynamicState, 2> dynamicStates = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = static_cast<std::uint32_t>(dynamicStates.size());
    dynamicState.pDynamicStates = dynamicStates.data();

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = static_cast<std::uint32_t>(shaderStages.size());
    pipelineInfo.pStages = shaderStages.data();
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = pipelineLayout_;
    pipelineInfo.renderPass = pass;
    pipelineInfo.subpass = 0;

    VkPipeline pipeline = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(
            frames.context_->device(),
            VK_NULL_HANDLE,
            1,
            &pipelineInfo,
            nullptr,
            &pipeline
        ) != VK_SUCCESS) {
        throw std::runtime_error("failed to create particle graphics pipeline");
    }
    return pipeline;
}

void VulkanRenderer::createBoundingBoxPipeline() {
    const std::filesystem::path shaderDirectory(kShaderBinaryDirectory);
    const auto vertShaderCode = readBinaryFile(shaderDirectory / "shader_bounding_box.vert.spv");
    const auto fragShaderCode = readBinaryFile(shaderDirectory / "shader_bounding_box.frag.spv");

    const VkShaderModule vertShaderModule = createShaderModule(vertShaderCode);
    const VkShaderModule fragShaderModule = createShaderModule(fragShaderCode);

    VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
    vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertShaderStageInfo.module = vertShaderModule;
    vertShaderStageInfo.pName = "main";

    VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
    fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    fragShaderStageInfo.module = fragShaderModule;
    fragShaderStageInfo.pName = "main";

    const VkPipelineShaderStageCreateInfo shaderStages[] = {
        vertShaderStageInfo,
        fragShaderStageInfo
    };

    const auto bindingDescription = Vulkan::meshBinding;
    const auto attributeDescriptions = Vulkan::meshAttributes;

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = 1;
    vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
    vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
    vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_FALSE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_FALSE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT |
        VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT |
        VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.logicOp = VK_LOGIC_OP_COPY;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;

    const std::vector<VkDynamicState> dynamicStates = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamicState.pDynamicStates = dynamicStates.data();

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = shaderStages;
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = pipelineLayout_;
    pipelineInfo.renderPass = targets.renderPass_;
    pipelineInfo.subpass = 0;

    const VkResult result = vkCreateGraphicsPipelines(
        frames.context_->device(),
        VK_NULL_HANDLE,
        1,
        &pipelineInfo,
        nullptr,
        &boundingBoxPipeline_
    );

    vkDestroyShaderModule(frames.context_->device(), fragShaderModule, nullptr);
    vkDestroyShaderModule(frames.context_->device(), vertShaderModule, nullptr);

    if (result != VK_SUCCESS) {
        throw std::runtime_error("failed to create bounding box pipeline!");
    }
}

VkShaderModule VulkanRenderer::createShaderModule(const std::vector<char>& code) const {
    VkShaderModuleCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    createInfo.codeSize = code.size();
    createInfo.pCode = reinterpret_cast<const uint32_t*>(code.data());

    VkShaderModule shaderModule = VK_NULL_HANDLE;
    if (vkCreateShaderModule(frames.context_->device(), &createInfo, nullptr, &shaderModule) != VK_SUCCESS) {
        throw std::runtime_error("failed to create shader module!");
    }
    return shaderModule;
}

} // namespace VulkCore
