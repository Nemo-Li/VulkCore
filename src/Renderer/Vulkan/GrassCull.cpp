#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "ShaderInterface.hpp"
#include "../HdrComposition.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <iostream>
#include <stdexcept>
#include "vulkcore/Renderer/Frustum.hpp"

namespace VulkCore {
using namespace renderer_detail;

namespace {

std::array<glm::vec4, 6> extractVulkanFrustumPlanes(const glm::mat4& clipFromLocal) {
    const glm::vec4 row0(clipFromLocal[0][0], clipFromLocal[1][0], clipFromLocal[2][0], clipFromLocal[3][0]);
    const glm::vec4 row1(clipFromLocal[0][1], clipFromLocal[1][1], clipFromLocal[2][1], clipFromLocal[3][1]);
    const glm::vec4 row2(clipFromLocal[0][2], clipFromLocal[1][2], clipFromLocal[2][2], clipFromLocal[3][2]);
    const glm::vec4 row3(clipFromLocal[0][3], clipFromLocal[1][3], clipFromLocal[2][3], clipFromLocal[3][3]);

    std::array<glm::vec4, 6> planes{
        row3 + row0, // Left:   w + x >= 0
        row3 - row0, // Right:  w - x >= 0
        row3 + row1, // Bottom: w + y >= 0
        row3 - row1, // Top:    w - y >= 0
        row2,        // Near:   z >= 0 (Vulkan depth [0, w])
        row3 - row2, // Far:    w - z >= 0
    };
    for (auto& plane : planes) {
        const float len = glm::length(glm::vec3(plane));
        if (len > 1.0e-12f && std::isfinite(len)) {
            plane /= len;
        } else {
            plane = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
        }
    }
    return planes;
}
} // namespace

void VulkanRenderer::recordGrassCull(VkCommandBuffer commandBuffer, const RenderPacket& packet,
    bool grassComputeActive) {
    const float grassBillboardVisibility = packet.grassBillboardVisibility;
    const auto& activeGrassLods = packet.activeGrassLods;

    auto& grassFrame = uploads.grassFrameBuffers_[frames.currentFrame_];
    const bool hasGrassInstances = grassFrame.totalInstances > 0 && grassFrame.source != nullptr;
    if (hasGrassInstances && grassFrame.uploadedRevision != grassFrame.stagedRevision &&
        grassFrame.pendingUploadBytes > 0 && grassFrame.staging != nullptr) {
        VkBufferCopy copyRegion{};
        copyRegion.size = grassFrame.pendingUploadBytes;
        vkCmdCopyBuffer(
            commandBuffer,
            grassFrame.staging->handle(),
            grassFrame.source->handle(),
            1,
            &copyRegion
        );
        VkBufferMemoryBarrier srcBarrier{};
        srcBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        srcBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        srcBarrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT |
            (grassComputeActive ? VK_ACCESS_SHADER_READ_BIT : 0u);
        srcBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        srcBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        srcBarrier.buffer = grassFrame.source->handle();
        srcBarrier.offset = 0;
        srcBarrier.size = grassFrame.pendingUploadBytes;
        vkCmdPipelineBarrier(
            commandBuffer,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
                (grassComputeActive ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : 0u),
            0, 0, nullptr, 1, &srcBarrier, 0, nullptr
        );
        grassFrame.uploadedRevision = grassFrame.stagedRevision;
        grassFrame.pendingUploadBytes = 0;
    }

    if (grassComputeActive) {
        static_assert(kGrassCardMinWidth == 0.30f, "Keep shader_grass_cull.comp widthCoverage in sync with kGrassCardMinWidth");
        UploadCache::GrassCullUniforms cull{};
        cull.model = packet.camera.model;
        cull.view = packet.camera.view;
        cull.frustumPlanes = extractVulkanFrustumPlanes(
            packet.camera.projection * packet.camera.view * packet.camera.model
        );
        cull.cameraPosition = packet.camera.cameraPosition;
        cull.screenParams = glm::vec4(
            std::abs(packet.camera.projection[1][1]),
            packet.camera.viewport.y,
            packet.grassHeightScale,
            grassBillboardVisibility
        );
        for (const auto lod : kGrassLods) {
            const auto slot = static_cast<std::size_t>(lod);
            if (slot < kGrassLodSlotCount) {
                cull.lodFades[slot] = grassFadeDistances(lod, packet.camera.paintedTerrain());
            }
        }
        for (std::size_t slot = 0; slot < kGrassLodSlotCount; ++slot) {
            const auto& span = grassFrame.lodSpans[slot];
            const std::uint32_t active = (activeGrassLods[slot] && span.instanceCount > 0) ? 1u : 0u;
            cull.lodRanges[slot] = glm::uvec4(
                span.firstInstance, span.instanceCount, active, static_cast<std::uint32_t>(slot)
            );
        }
        cull.meta = glm::uvec4(grassFrame.totalInstances, packet.camera.paintedTerrain() ? 1u : 0u, 0u, 0u);
        grassFrame.cullUniform->upload(&cull, sizeof(cull));

        std::array<VkDrawIndexedIndirectCommand, kGrassLodSlotCount> indirectCmds{};
        for (std::size_t slot = 0; slot < kGrassLodSlotCount; ++slot) {
            const auto geometry = terrainGrassTemplate(static_cast<GrassLod>(slot), packet.camera.paintedTerrain());
            indirectCmds[slot].indexCount = geometry.indexCount;
            indirectCmds[slot].instanceCount = 0;
            indirectCmds[slot].firstIndex = geometry.firstIndex;
            indirectCmds[slot].vertexOffset = 0;
            indirectCmds[slot].firstInstance = 0;
        }
        vkCmdUpdateBuffer(
            commandBuffer,
            grassFrame.indirect->handle(),
            0,
            sizeof(indirectCmds),
            indirectCmds.data()
        );

        VkBufferMemoryBarrier indirectResetBarrier{};
        indirectResetBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        indirectResetBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        indirectResetBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        indirectResetBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        indirectResetBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        indirectResetBarrier.buffer = grassFrame.indirect->handle();
        indirectResetBarrier.offset = 0;
        indirectResetBarrier.size = sizeof(indirectCmds);
        vkCmdPipelineBarrier(
            commandBuffer,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0, 0, nullptr, 1, &indirectResetBarrier, 0, nullptr
        );

        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, grassCullPipeline_);
        vkCmdBindDescriptorSets(
            commandBuffer,
            VK_PIPELINE_BIND_POINT_COMPUTE,
            grassCullPipelineLayout_,
            0,
            1,
            &grassFrame.cullDescriptorSet,
            0,
            nullptr
        );
        const std::uint32_t workgroupCount = (grassFrame.totalInstances + 63u) / 64u;
        vkCmdDispatch(commandBuffer, workgroupCount, 1, 1);

        std::array<VkBufferMemoryBarrier, 2> postCullBarriers{};
        postCullBarriers[0].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        postCullBarriers[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        postCullBarriers[0].dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
        postCullBarriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        postCullBarriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        postCullBarriers[0].buffer = grassFrame.indirect->handle();
        postCullBarriers[0].offset = 0;
        postCullBarriers[0].size = sizeof(indirectCmds);

        postCullBarriers[1].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        postCullBarriers[1].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        postCullBarriers[1].dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
        postCullBarriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        postCullBarriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        postCullBarriers[1].buffer = grassFrame.compacted->handle();
        postCullBarriers[1].offset = 0;
        postCullBarriers[1].size =
            static_cast<VkDeviceSize>(grassFrame.totalInstances) * sizeof(GrassInstance);

        vkCmdPipelineBarrier(
            commandBuffer,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
            0, 0, nullptr,
            static_cast<std::uint32_t>(postCullBarriers.size()),
            postCullBarriers.data(),
            0, nullptr
        );
    }

}

} // namespace VulkCore
