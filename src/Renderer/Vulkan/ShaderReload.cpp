#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include "ShaderInterface.hpp"
#include "../HdrComposition.hpp"

namespace VulkCore {
using namespace renderer_detail;

ShaderConfiguration VulkanRenderer::replaceShader(ShaderStage stage, const std::string& name,
    std::string_view family, std::optional<std::uint32_t> materialIndex,
    const std::vector<MaterialData>& materials, const std::vector<char>& code,
    const std::string& casterName, const std::vector<char>& casterCode,
    const std::function<void()>& publish) {
    const auto device = frames.context_->device();
    std::vector<std::pair<VkPipeline*, VkPipeline>> fixedPipelines;
    std::unordered_map<std::string, VkPipeline> materialPipelines;
    auto& stageBinaries = availableShaders_[static_cast<std::size_t>(stage)];
    VkShaderModule oldModule = VK_NULL_HANDLE;
    VkShaderModule candidateModule = VK_NULL_HANDLE;
    VkShaderModule oldCasterModule = VK_NULL_HANDLE;
    VkShaderModule candidateCasterModule = VK_NULL_HANDLE;
    bool registered = false;
    ShaderConfiguration selectedConfiguration;
    try {
        if (!casterCode.empty()) {
                candidateCasterModule = createShaderModule(casterCode);
                oldCasterModule = shaderModules_[casterName];
                shaderModules_[casterName] = candidateCasterModule;
        }
        candidateModule = createShaderModule(code);
        oldModule = shaderModules_[name];
        shaderModules_[name] = candidateModule;
        if (materialIndex && std::find(stageBinaries.begin(), stageBinaries.end(), name) == stageBinaries.end()) {
            stageBinaries.push_back(name);
            registered = true;
        }

        fixedPipelines.reserve(5);
        if (family == "skybox") {
            fixedPipelines.emplace_back(&skyboxPipeline_, createSkyboxPipeline(targets.sceneRenderPass_));
            if (targets.hdrComposition_) fixedPipelines.emplace_back(&hdrSkyboxPipeline_,
                createSkyboxPipeline(targets.hdrComposition_->geometryPass()));
        } else if (family == "particle") {
            fixedPipelines.emplace_back(&particleAlphaPipeline_, createParticlePipeline(false, targets.renderPass_));
            fixedPipelines.emplace_back(&particleAdditivePipeline_, createParticlePipeline(true, targets.renderPass_));
            if (targets.sunShadowRenderPass_) {
                fixedPipelines.emplace_back(&targets.sunShadowParticlePipeline_, createParticlePipeline(false, targets.sunShadowRenderPass_));
            }
            if (targets.hdrComposition_) {
                fixedPipelines.emplace_back(&hdrParticleAlphaPipeline_,
                    createParticlePipeline(false, targets.hdrComposition_->geometryPass()));
                fixedPipelines.emplace_back(&hdrParticleAdditivePipeline_,
                    createParticlePipeline(true, targets.hdrComposition_->geometryPass()));
            }
        } else if (materialIndex) {
            selectedConfiguration = materials.at(*materialIndex).shaderConfiguration;
            selectedConfiguration.shader(stage) = name;
            if (name == defaultShaderForStage(stage)) {
                fixedPipelines.emplace_back(&graphicsPipeline_,
                    createMaterialGraphicsPipeline({}, {}, targets.renderPass_, VK_CULL_MODE_BACK_BIT));
            }
            for (std::size_t i = 0; i < materials.size(); ++i) {
                const auto& material = materials[i];
                const auto& configuration = i == *materialIndex ? selectedConfiguration : material.shaderConfiguration;
                const auto& configuredName = configuration.shader(stage);
                if ((configuredName.empty() ? defaultShaderForStage(stage) : configuredName) != name) continue;
                const auto buildPipeline = [&](bool hdr, VkCullModeFlags cullMode) {
                    auto key = graphicsPipelineKey(configuration, material, hdr, cullMode);
                    if (materialPipelines.contains(key)) return;
                    const VkRenderPass pass = hdr ? targets.hdrComposition_->geometryPass() : targets.renderPass_;
                    const auto pipeline = createMaterialGraphicsPipeline(configuration, material, pass, cullMode);
                    materialPipelines.emplace(std::move(key), pipeline);
                };
                const auto buildCullModes = [&](bool hdr) {
                    if (material.doubleSided && material.drawBackFacesFirst && isTransparentMaterial(material)) {
                        buildPipeline(hdr, VK_CULL_MODE_FRONT_BIT);
                        buildPipeline(hdr, VK_CULL_MODE_BACK_BIT);
                    } else {
                        buildPipeline(hdr, material.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT);
                    }
                };
                buildCullModes(false);
                if (targets.hdrComposition_) buildCullModes(true);
            }
        }
        frames.context_->waitIdle();
        publish();
    } catch (...) {
        for (const auto& [target, pipeline] : fixedPipelines) vkDestroyPipeline(device, pipeline, nullptr);
        for (const auto& [key, pipeline] : materialPipelines) vkDestroyPipeline(device, pipeline, nullptr);
        if (candidateModule) {
            if (oldModule) shaderModules_[name] = oldModule;
            else shaderModules_.erase(name);
            vkDestroyShaderModule(device, candidateModule, nullptr);
        }
        if (candidateCasterModule) {
            if (oldCasterModule) shaderModules_[casterName] = oldCasterModule;
            else shaderModules_.erase(casterName);
            vkDestroyShaderModule(device, candidateCasterModule, nullptr);
        }
        if (registered) std::erase(stageBinaries, name);
        throw;
    }

    for (auto& [target, pipeline] : fixedPipelines) {
        if (*target) vkDestroyPipeline(device, *target, nullptr);
        *target = pipeline;
    }
    for (auto& [key, pipeline] : materialPipelines) {
        if (const auto old = nodeGraphicsPipelines_.find(key); old != nodeGraphicsPipelines_.end()) {
            vkDestroyPipeline(device, old->second, nullptr);
            old->second = pipeline;
        } else {
            nodeGraphicsPipelines_.emplace(key, pipeline);
        }
        failedNodeGraphicsPipelineKeys_.erase(key);
    }
    if (oldModule) vkDestroyShaderModule(device, oldModule, nullptr);
    if (oldCasterModule) vkDestroyShaderModule(device, oldCasterModule, nullptr);
    if (materialIndex) {
        // Snapshot variants are compiled alongside the originals by CMake.
        // A live edit only supplies the ordinary program, so use it for both passes.
        if (stage != ShaderStage::Fragment || name == kDefaultFragmentShader || name == "shader_terrain.frag")
            sharedSnapshotEnabled_ = false;
        // Rebuild all shader-dependent variants from the new programs.
        std::erase_if(nodeGraphicsPipelines_, [device](const auto& entry) {
            if (entry.first.find(";sunCaster;") == std::string::npos &&
                !entry.first.ends_with(";paintedBlades")) return false;
            vkDestroyPipeline(device, entry.second, nullptr);
            return true;
        });
        std::erase_if(failedNodeGraphicsPipelineKeys_, [](const std::string& key) {
            return key.find(";sunCaster;") != std::string::npos || key.ends_with(";paintedBlades");
        });
    }
    return selectedConfiguration;
}

} // namespace VulkCore
