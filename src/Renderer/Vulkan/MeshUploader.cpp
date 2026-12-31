#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "ShaderInterface.hpp"
#include "../HdrComposition.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <algorithm>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace VulkCore {
using namespace renderer_detail;

void VulkanRenderer::collectRetiredMeshes() {
    std::erase_if(uploads.retired, [&](const auto& mesh) {
        return mesh.lastSubmission <= frames.submissions.completed();
    });
}

void VulkanRenderer::uploadVertexSlot(std::size_t slot, std::span<const Vertex> vertices, bool preferDeviceLocal) {
    const Vertex emptyVertex{};
    const Vertex* vertexData = vertices.empty()
        ? &emptyVertex
        : vertices.data();
    const std::size_t vertexCount = std::max<std::size_t>(1, vertices.size());
    const VkDeviceSize bufferSize = sizeof(Vertex) * vertexCount;

    if (slot == 0) {
        uploads.candidate = {};
        uploads.candidate.vertices.resize(kMaxFramesInFlight);
    }
    auto& candidate = uploads.candidate;
    auto& vertexBuffer = candidate.vertices.at(slot);
    // Upload the base mesh once. Allocate each slot's animation staging lazily.
    if (candidate.residentVertices) return;
    vertexBuffer = std::make_unique<Buffer>(
        *frames.context_,
        bufferSize,
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );
    vertexBuffer->upload(vertexData, bufferSize);
    if (preferDeviceLocal && slot == 0 && !vertices.empty()) {
        auto& resident = candidate.residentVertices;
        try {
            resident = std::make_unique<Buffer>(*frames.context_, bufferSize,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        } catch (const std::runtime_error& error) {
            std::cerr << "Using host vertex buffers: " << error.what() << '\n';
            return;
        }
        frames.context_->copyBuffer(vertexBuffer->handle(), resident->handle(), bufferSize);
        vertexBuffer.reset();
    }
}

void VulkanRenderer::commitMesh(std::span<const std::uint32_t> indices) {
    const std::uint32_t emptyIndex = 0;
    const std::uint32_t* indexData = indices.empty()
        ? &emptyIndex
        : indices.data();
    const std::size_t indexCount = std::max<std::size_t>(1, indices.size());
    const VkDeviceSize bufferSize = sizeof(std::uint32_t) * indexCount;
    Buffer indexStagingBuffer(
        *frames.context_,
        bufferSize,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );
    indexStagingBuffer.upload(indexData, bufferSize);

    auto& candidate = uploads.candidate;
    if (candidate.vertices.size() != kMaxFramesInFlight ||
        (!candidate.residentVertices &&
         std::any_of(candidate.vertices.begin(), candidate.vertices.end(), [](const auto& b) { return !b; }))) {
        throw std::logic_error("Incomplete vertex upload");
    }
    candidate.indices = std::make_unique<Buffer>(
        *frames.context_,
        bufferSize,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
    );
    frames.context_->copyBuffer(indexStagingBuffer.handle(), candidate.indices->handle(), bufferSize);

    // All allocations and copies succeeded. Publish every frame slot together.
    if (uploads.indexBuffer_ && frames.submissions.last() > frames.submissions.completed()) {
        uploads.retired.reserve(uploads.retired.size() + 1);
        uploads.retired.push_back({frames.submissions.last(),
            {std::move(uploads.vertexBuffers_), std::move(uploads.indexBuffer_),
             std::move(uploads.residentVertices), std::move(uploads.skinning)}});
    }
    uploads.vertexBuffers_ = std::move(candidate.vertices);
    uploads.indexBuffer_ = std::move(candidate.indices);
    uploads.residentVertices = std::move(candidate.residentVertices);
    uploads.skinning = std::move(candidate.skinning);
    uploads.vertexCopies.clear();
}

// Pack the union of the changed intervals. Scene geometry and instance records
// can lie between animated models, so never copy the gaps from staging.
static VkDeviceSize planVertexCopies(std::span<const VertexPatch> patches, VkDeviceSize capacity,
                                     std::vector<VkBufferCopy>& copies) {
    copies.clear();
    for (const auto& patch : patches) {
        if (patch.target != VertexTarget::Scene || patch.vertices.empty()) continue;
        if (patch.firstVertex > capacity / sizeof(Vertex) ||
            patch.vertices.size() > capacity / sizeof(Vertex) - patch.firstVertex)
            throw std::out_of_range("Scene vertex patch exceeds resident buffer");
        copies.push_back({0, patch.firstVertex * sizeof(Vertex), patch.vertices.size_bytes()});
    }
    std::sort(copies.begin(), copies.end(), [](const auto& a, const auto& b) {
        return a.dstOffset < b.dstOffset;
    });
    std::size_t count = 0;
    VkDeviceSize bytes = 0;
    for (const auto range : copies) {
        if (count && range.dstOffset <= copies[count - 1].dstOffset + copies[count - 1].size) {
            auto& previous = copies[count - 1];
            previous.size = std::max(previous.size, range.dstOffset + range.size - previous.dstOffset);
            bytes = previous.srcOffset + previous.size;
        } else {
            copies[count++] = {bytes, range.dstOffset, range.size};
            bytes += range.size;
        }
    }
    copies.resize(count);
    return bytes;
}

void VulkanRenderer::recordVertexUpdates(VkCommandBuffer commands) const {
    const auto& copies = uploads.vertexCopies;
    if (copies.empty()) return;

    // All frame slots share this destination on the graphics queue. The slot
    // fence protects staging only. Finish earlier reads/writes before patching,
    // then make the new pose visible to every shadow and scene draw.
    VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = uploads.residentVertices->handle();
    barrier.size = VK_WHOLE_SIZE;
    barrier.srcAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    VkPipelineStageFlags previous = VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    if (uploads.skinning) {
        previous |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        barrier.srcAccessMask |= VK_ACCESS_SHADER_WRITE_BIT;
    }
    vkCmdPipelineBarrier(commands, previous,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 1, &barrier, 0, nullptr);
    vkCmdCopyBuffer(commands, uploads.vertexBuffers_[frames.currentFrame_]->handle(), barrier.buffer,
        static_cast<std::uint32_t>(copies.size()), copies.data());
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
        0, 0, nullptr, 1, &barrier, 0, nullptr);
}

void VulkanRenderer::uploadGrass(const RenderPacket& packet) {
    const auto instances = packet.grassInstances;
    auto& frame = uploads.grassFrameBuffers_[frames.currentFrame_];
    // This slot's fence has completed. Share one terrain-projected instance
    // stream between rocks, near petals and far discs, independent of blade LODs.
    if (!packet.detailInstances.empty() && (!frame.details || frame.detailRevision != packet.detailRevision)) {
        const auto bytes = packet.detailInstances.size_bytes();
        if (!frame.details || frame.details->size() < bytes) {
            frame.details = std::make_unique<Buffer>(*frames.context_, bytes + bytes / 4,
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        }
        frame.details->upload(packet.detailInstances.data(), bytes);
        frame.detailRevision = packet.detailRevision;
    }
    if (instances.empty()) {
        frame.totalInstances = 0;
        frame.pendingUploadBytes = 0;
        frame.lodSpans = {};
        frame.lodSpansContiguous = false;
        frame.stagedRevision = packet.grassRevision;
        frame.uploadedRevision = packet.grassRevision;
        return;
    }

    constexpr auto hostMemory =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (!uploads.grassIndexBuffer_) {
        constexpr VkDeviceSize indexBytes = sizeof(kGrassIndexBuffer);
        Buffer indexStaging(
            *frames.context_, indexBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, hostMemory
        );
        indexStaging.upload(kGrassIndexBuffer.data(), indexBytes);
        uploads.grassIndexBuffer_ = std::make_unique<Buffer>(
            *frames.context_,
            indexBytes,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        );
        frames.context_->copyBuffer(indexStaging.handle(), uploads.grassIndexBuffer_->handle(), indexBytes);
    }

    if (frame.stagedRevision == packet.grassRevision) return;
    const VkDeviceSize size = sizeof(GrassInstance) * instances.size();
    const VkDeviceSize allocSize = size + size / 4;

    std::array<UploadCache::GrassLodSpan, kGrassLodSlotCount> spans{};
    bool spansContiguous = true;
    for (const auto& range : packet.grassRanges) {
        const auto slot = static_cast<std::size_t>(range.lod);
        if (slot >= kGrassLodSlotCount) {
            spansContiguous = false;
            break;
        }
        auto& span = spans[slot];
        if (span.instanceCount == 0) {
            span.firstInstance = range.firstInstance;
            span.instanceCount = range.instanceCount;
        } else if (span.firstInstance + span.instanceCount == range.firstInstance) {
            span.instanceCount += range.instanceCount;
        } else {
            spansContiguous = false;
            break;
        }
    }
    frame.lodSpans = spans;
    frame.lodSpansContiguous = spansContiguous;
    frame.totalInstances = static_cast<std::uint32_t>(instances.size());

    // drawFrame has already waited for this frame's fence. Allocations for
    // other in-flight frames stay resident; the staging copy to DEVICE_LOCAL
    // is recorded asynchronously in the current frame's command buffer.
    if (!frame.staging || frame.staging->size() < size) {
        frame.staging = std::make_unique<Buffer>(
            *frames.context_, allocSize, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, hostMemory
        );
    }
    frame.staging->upload(instances.data(), size);

    bool descriptorsDirty = false;
    if (!frame.source || frame.source->size() < size) {
        VkBufferUsageFlags sourceUsage =
            VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
        if (grassComputeEnabled_) {
            sourceUsage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        }
        frame.source = std::make_unique<Buffer>(
            *frames.context_, allocSize, sourceUsage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        );
        descriptorsDirty = true;
    }
    if (grassComputeEnabled_ && (!frame.compacted || frame.compacted->size() < size)) {
        frame.compacted = std::make_unique<Buffer>(
            *frames.context_,
            allocSize,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        );
        descriptorsDirty = true;
    }
    if (grassComputeEnabled_ && descriptorsDirty) {
        updateGrassCullDescriptorSet(frames.currentFrame_);
    }

    frame.stagedRevision = packet.grassRevision;
    frame.pendingUploadBytes = size;
}

void VulkanRenderer::createParticleBuffer(std::size_t capacity) {
    const VkDeviceSize bufferSize = sizeof(ParticleVertex) * capacity;
    uploads.particleVertexBuffers_.resize(kMaxFramesInFlight);
    for (auto& particleVertexBuffer : uploads.particleVertexBuffers_) {
        particleVertexBuffer = std::make_unique<Buffer>(
            *frames.context_,
            bufferSize,
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
        );
    }
}

void VulkanRenderer::createBoundingBoxBuffers(std::size_t bytes) {
    uploads.boundingBoxVertexBuffers_.resize(kMaxFramesInFlight);
    const VkDeviceSize bufferSize = bytes;
    for (auto& boundingBoxVertexBuffer : uploads.boundingBoxVertexBuffers_) {
        boundingBoxVertexBuffer = std::make_unique<Buffer>(
            *frames.context_,
            bufferSize,
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
        );
    }
}

void VulkanRenderer::uploadRoadIndex(const RenderPacket& packet) {
    auto& frame = uploads.roadFrameBuffers_[frames.currentFrame_];
    if (frame.revision == packet.roadRevision || packet.roadIndex.empty()) return;
    const VkDeviceSize size = packet.roadIndex.size_bytes();
    // This frame's fence has completed. Other frames keep their own snapshots.
    if (frame.buffer->size() < size) {
        frame.buffer = std::make_unique<Buffer>(*frames.context_, size + size / 2,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        bindRoadIndex(frames.currentFrame_, packet.materials.size());
    }
    frame.buffer->upload(packet.roadIndex.data(), size);
    frame.revision = packet.roadRevision;
}
void VulkanRenderer::uploadFrame(const RenderPacket& packet) {
    uploadEffects();
    if (targets.sunShadowsActive_ && packet.clipFromScene) {
        for (std::size_t i = 0; i < targets.shadowViews.size(); ++i) {
            const auto& shadow = targets.shadowViews[i];
            uploads.uniformBuffers_[frames.currentFrame_]->upload(&shadow, sizeof(shadow), uploads.uniformSliceStride_ * (i + 1));
        }
    }
    uploadRoadIndex(packet);
    uploadGrass(packet);
    auto& slices = uploads.sliceBuffers[frames.currentFrame_];
    auto& revision = uploads.sliceRevision[frames.currentFrame_];
    if (!packet.sliceVertices.empty() && (!slices || revision != packet.sliceRevision)) {
        const auto bytes = packet.sliceVertices.size_bytes();
        if (!slices || slices->size() < bytes) {
            slices = std::make_unique<Buffer>(*frames.context_, bytes + bytes / 4, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        }
        slices->upload(packet.sliceVertices.data(), bytes);
        revision = packet.sliceRevision;
    }
    if (packet.clipFromScene) uploads.uniformBuffers_[frames.currentFrame_]->upload(&packet.camera, sizeof(packet.camera));
    if (packet.preview) {
        if (!hooks.preview) throw std::logic_error("Preview resources not attached");
        const auto& camera = packet.preview->camera;
        hooks.preview->uniforms[frames.currentFrame_]->upload(&camera, sizeof(camera));
    }
    auto& slot = uploads.vertexBuffers_.at(frames.currentFrame_);
    auto& copies = uploads.vertexCopies;
    if (uploads.residentVertices) {
        const auto bytes = planVertexCopies(packet.patches, uploads.residentVertices->size(), copies);
        if (bytes && (!slot || slot->size() < bytes)) {
            slot = std::make_unique<Buffer>(*frames.context_, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        }
    }
    for (const auto& patch : packet.patches) {
        if (patch.vertices.empty()) continue;
        VkDeviceSize offset = patch.firstVertex * sizeof(Vertex);
        Buffer* buffer = nullptr;
        if (patch.target == VertexTarget::Scene) {
            buffer = slot.get();
            if (uploads.residentVertices) {
                // Apply overlapping patches in packet order, as on the host path.
                const auto after = std::upper_bound(copies.begin(), copies.end(), offset,
                    [](VkDeviceSize start, const auto& region) { return start < region.dstOffset; });
                const auto& region = *std::prev(after);
                offset = region.srcOffset + (offset - region.dstOffset);
            }
        } else if (packet.preview) buffer = hooks.preview->vertices[frames.currentFrame_].get();
        if (!buffer) throw std::logic_error("Missing vertex patch target");
        buffer->upload(patch.vertices.data(), patch.vertices.size_bytes(), offset);
    }
    if (!packet.particleVertices.empty() && frames.currentFrame_ < uploads.particleVertexBuffers_.size()) {
        uploads.particleVertexBuffers_[frames.currentFrame_]->upload(packet.particleVertices.data(), packet.particleVertices.size_bytes());
    }
    if (!packet.boundingBox.empty() && frames.currentFrame_ < uploads.boundingBoxVertexBuffers_.size()) {
        uploads.boundingBoxVertexBuffers_[frames.currentFrame_]->upload(packet.boundingBox.data(), packet.boundingBox.size_bytes());
    }
    VkDeviceSize size = 0;
    for (const auto& ghost : packet.afterimages) {
        if (ghost.age < kDashAfterimageFade) size += sizeof(Vertex) * ghost.vertices.size();
    }
    if (!size) return;

    // The fence for frames.currentFrame_ has already signaled before scene updates.
    auto& buffer = uploads.playerAfterimageBuffers_[frames.currentFrame_];
    if (!buffer || buffer->size() < size) {
        buffer = std::make_unique<Buffer>(*frames.context_, size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    }
    VkDeviceSize offset = 0;
    for (const auto& ghost : packet.afterimages) {
        if (ghost.age >= kDashAfterimageFade) continue;
        const VkDeviceSize bytes = sizeof(Vertex) * ghost.vertices.size();
        buffer->upload(ghost.vertices.data(), bytes, offset);
        offset += bytes;
    }
}

} // namespace VulkCore
