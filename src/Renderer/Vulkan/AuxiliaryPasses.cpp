#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "ShaderInterface.hpp"
#include "../HdrComposition.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <iostream>
#include <stdexcept>

namespace VulkCore {
using namespace renderer_detail;

void VulkanRenderer::recordLoading(VkCommandBuffer commandBuffer, uint32_t imageIndex, bool captureScreenshot) {
    const auto extent = frames.swapChain_->extent();
    // The live scene can be between GPU rebuild steps. Draw only the
    // loading UI and reuse the usual attachment/layout transitions.
    std::array<VkClearValue, 2> clearValues{};
    clearValues[0].color = {{0.015f, 0.02f, 0.03f, 1.0f}};
    clearValues[1].depthStencil = {1.0f, 0};
    VkRenderPassBeginInfo pass{};
    pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    pass.renderPass = targets.sceneRenderPass_;
    pass.framebuffer = targets.sceneRenderTargets_[frames.currentFrame_].framebuffer;
    pass.renderArea.extent = extent;
    pass.clearValueCount = static_cast<std::uint32_t>(clearValues.size());
    pass.pClearValues = clearValues.data();
    vkCmdBeginRenderPass(commandBuffer, &pass, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdEndRenderPass(commandBuffer);
    recordLegacySceneTransfer(commandBuffer, imageIndex);
    pass.renderPass = targets.renderPass_;
    pass.framebuffer = frames.swapChain_->framebuffers()[imageIndex];
    pass.clearValueCount = 0;
    pass.pClearValues = nullptr;
    vkCmdBeginRenderPass(commandBuffer, &pass, VK_SUBPASS_CONTENTS_INLINE);
    hooks.overlay(commandBuffer);
    vkCmdEndRenderPass(commandBuffer);
    if (captureScreenshot) recordScreenshotCopy(commandBuffer, imageIndex);
    if (vkEndCommandBuffer(commandBuffer) != VK_SUCCESS) {
        throw std::runtime_error("failed to record loading command buffer");
    }
}

void VulkanRenderer::recordShadowAtlas(VkCommandBuffer commandBuffer,
    const std::function<void(std::uint32_t)>& draw) {
    if (targets.sunShadowRenderPass_) {
        const auto atlasSize = 2 * targets.sunShadowTileSize_;
        VkClearValue clearDepth{};
        clearDepth.depthStencil = {1.0f, 0};
        VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        pass.renderPass = targets.sunShadowRenderPass_;
        pass.framebuffer = targets.sunShadowTargets_[frames.currentFrame_].framebuffer;
        pass.renderArea.extent = {atlasSize, atlasSize};
        pass.clearValueCount = 1;
        pass.pClearValues = &clearDepth;
        vkCmdBeginRenderPass(commandBuffer, &pass, VK_SUBPASS_CONTENTS_INLINE);
        if (targets.sunShadowsActive_) {
            for (std::uint32_t i = 0; i < kSunShadowCascadeCount; ++i) {
                const auto x = (i % 2) * targets.sunShadowTileSize_;
                const auto y = (i / 2) * targets.sunShadowTileSize_;
                const float tile = static_cast<float>(targets.sunShadowTileSize_);
                const VkViewport shadowViewport{static_cast<float>(x), static_cast<float>(y), tile, tile, 0.0f, 1.0f};
                const auto uv = targets.shadowReceivers[i].uvBounds();
                const auto lo = glm::ivec2(glm::floor(glm::vec2(uv) * tile));
                const auto hi = glm::ivec2(glm::ceil(glm::vec2(uv.z, uv.w) * tile));
                const VkRect2D shadowScissor{{static_cast<std::int32_t>(x) + lo.x, static_cast<std::int32_t>(y) + lo.y},
                                            {static_cast<std::uint32_t>(hi.x - lo.x), static_cast<std::uint32_t>(hi.y - lo.y)}};
                vkCmdSetViewport(commandBuffer, 0, 1, &shadowViewport);
                vkCmdSetScissor(commandBuffer, 0, 1, &shadowScissor);
                draw(i);
            }
        }
        vkCmdEndRenderPass(commandBuffer);
    }
}

constexpr VkExtent2D kPreviewExtent{768, 480};
void VulkanRenderer::recordResourcePreview(VkCommandBuffer commandBuffer, const PreviewPacket& packet) {
    auto& preview = *hooks.preview;
    const auto& target = preview.targets[frames.currentFrame_];
    const std::array<VkClearValue, 2> clear{{{{{0.0f, 0.0f, 0.0f, 0.0f}}}, {{{1.0f, 0}}}}};
    VkRenderPassBeginInfo pass{};
    pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    pass.renderPass = targets.sceneRenderPass_;
    pass.framebuffer = target.framebuffer;
    pass.renderArea.extent = kPreviewExtent;
    pass.clearValueCount = static_cast<std::uint32_t>(clear.size());
    pass.pClearValues = clear.data();
    vkCmdBeginRenderPass(commandBuffer, &pass, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0, 0, static_cast<float>(kPreviewExtent.width), static_cast<float>(kPreviewExtent.height), 0, 1};
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer, 0, 1, &pass.renderArea);
    const auto vertexBuffer = preview.vertices[frames.currentFrame_]->handle();
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(commandBuffer, 0, 1, &vertexBuffer, &offset);
    vkCmdBindIndexBuffer(commandBuffer, preview.indices->handle(), 0, VK_INDEX_TYPE_UINT32);
    for (const auto* draw : packet.draws) {
        const auto& part = *draw;
        const auto& material = packet.materials[part.materialIndex];
        const auto& textures = preview.textures[part.materialIndex];
        // An isolated asset can be inspected from either side, including open shells.
        const auto pipeline = graphicsPipelineForMaterial(material, false, VK_CULL_MODE_NONE);
        if (!pipeline) continue;
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        const auto set = preview.descriptorSets[frames.currentFrame_ * packet.materials.size() + part.materialIndex];
        const std::uint32_t uniformOffset = 0;
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
            pipelineLayout_, 0, 1, &set, 1, &uniformOffset);
        MaterialPushConstants params{};
        params.baseColor = material.baseColor;
        params.metallic = material.metallic;
        params.roughness = material.roughness;
        params.opacity = material.opacity;
        params.waterSurface = glm::vec4(material.emissionColor, material.emissionStrength);
        params.textureFlags = (textures[0] ? 1u : 0u) | (textures[1] ? 2u : 0u) | (textures[2] ? 4u : 0u);
        if (!isTransparentMaterial(material)) params.textureFlags |= kOpaquePreviewFlag;
        if (material.alphaCutoff >= 0.0f) {
            params.textureFlags |= kAlphaTestFlag;
            params.waterFlow.x = material.alphaCutoff;
        }
        vkCmdPushConstants(commandBuffer, pipelineLayout_, kMaterialPushConstantStageFlags, 0, sizeof(params), &params);
        vkCmdDrawIndexed(commandBuffer, part.indexCount, 1, part.firstIndex, 0, 0);
    }
    vkCmdEndRenderPass(commandBuffer);

    // The presentation pass samples this frame's preview through ImGui.
    VkImageMemoryBarrier ready{};
    ready.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    ready.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    ready.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    ready.oldLayout = ready.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    ready.srcQueueFamilyIndex = ready.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    ready.image = target.colorImage;
    ready.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &ready);
}

} // namespace VulkCore
