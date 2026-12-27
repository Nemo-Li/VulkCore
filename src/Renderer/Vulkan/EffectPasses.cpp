#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "ShaderInterface.hpp"
#include "../HdrComposition.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <iostream>
#include <stdexcept>
#include "RealtimeEffect.hpp"

namespace VulkCore {
using namespace renderer_detail;

using namespace effect_detail;

void VulkanRenderer::uploadEffects() {
    for (auto* effect : options.effects) {
        for (auto& layer : effect->layers) {
            auto& frame = layer.frames[frames.currentFrame_];
            if (!frame.active || layer.kind == Light) continue;
            frame.uniform->upload(&layer.uniforms, sizeof(layer.uniforms));
            if (frame.ribbon) {
                frame.ribbon->upload(layer.ribbonVertices.data(), layer.ribbonVertices.size() * sizeof(EffectVertex));
            }
        }
    }
}

void VulkanRenderer::drawRealtimeEffects(VkCommandBuffer commands, bool hdr) {
    const auto& target = targets.sceneRenderTargets_[frames.currentFrame_];
    constexpr auto layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkDescriptorImageInfo depth{target.depthSampler, target.depthImageView, layout};
    const VkDescriptorImageInfo color{target.colorSampler, target.colorImageView, layout};
    for (auto* instance : options.effects) {
        auto& effect = *instance;
        const bool drawable = std::any_of(effect.layers.begin(), effect.layers.end(), [&](const auto& layer) {
            return layer.kind <= Ribbon && layer.frames[frames.currentFrame_].active;
        });
        if (!drawable) continue;
        effect.preparePipelines(hdr ? targets.hdrComposition_->geometryPass() : targets.renderPass_,
            hdr ? targets.hdrComposition_->effectPostPass() : VK_NULL_HANDLE);
        for (auto& layer : effect.layers) {
            if (layer.kind > Ribbon || !layer.frames[frames.currentFrame_].active) continue;
            const VkDescriptorImageInfo white{uploads.fallbackTexture_->sampler(), uploads.fallbackTexture_->imageView(), layout};
            const bool readsOpaque = layer.flags & OpaqueInput;
            effect.draw(commands, layer, frames.currentFrame_, uploads.uniformBuffers_[frames.currentFrame_]->handle(),
                readsOpaque ? depth : white, readsOpaque ? color : white, *uploads.fallbackTexture_);
        }
    }
}

unsigned VulkanRenderer::drawRealtimePost(VkCommandBuffer commands, unsigned source, bool afterBloom) {
    if (!targets.hdrComposition_->effectPostPass()) return source;
    unsigned count = 0;
    const auto& target = targets.sceneRenderTargets_[frames.currentFrame_];
    constexpr auto layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkDescriptorImageInfo depth{target.depthSampler, target.depthImageView, layout};
    const VkDescriptorImageInfo white{uploads.fallbackTexture_->sampler(), uploads.fallbackTexture_->imageView(), layout};
    for (auto* instance : options.effects) {
        auto& effect = *instance;
        for (auto& layer : effect.layers) {
            if (layer.kind != Post || !layer.frames[frames.currentFrame_].active || bool(layer.flags & AfterBloom) != afterBloom) continue;
            if (++count > 8) return source;
            effect.preparePipelines(targets.hdrComposition_->geometryPass(), targets.hdrComposition_->effectPostPass());
            const auto destination = targets.hdrComposition_->beginEffectPost(commands, frames.currentFrame_, source);
            effect.draw(commands, layer, frames.currentFrame_, uploads.uniformBuffers_[frames.currentFrame_]->handle(),
                (layer.flags & OpaqueInput) ? depth : white, targets.hdrComposition_->effectPostSource(frames.currentFrame_, source), *uploads.fallbackTexture_);
            vkCmdEndRenderPass(commands);
            source = destination;
        }
    }
    return source;
}

} // namespace VulkCore
