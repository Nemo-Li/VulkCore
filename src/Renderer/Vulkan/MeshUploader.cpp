#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "ShaderInterface.hpp"
#include "../HdrComposition.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace VulkCore {
using namespace renderer_detail;

void VulkanRenderer::collectRetiredMeshes() {
    std::erase_if(uploads.retired, [&](const auto& mesh) {
        return mesh.lastSubmission <= frames.submissions.completed();
    });
}

void VulkanRenderer::uploadVertexSlot(std::size_t slot, std::span<const Vertex> vertices, bool cacheStatic) {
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
    auto& vertexBuffer = uploads.candidate.vertices.at(slot);
    vertexBuffer = std::make_unique<Buffer>(
        *frames.context_,
        bufferSize,
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );
    vertexBuffer->upload(vertexData, bufferSize);
    // The meadow animates on the GPU. All frames and light views can fetch
    // its immutable mesh from a single device-local copy instead of over PCIe.
    if (cacheStatic && slot == 0 && !vertices.empty()) {
        auto& resident = uploads.candidate.residentVertices;
        try {
            resident = std::make_unique<Buffer>(*frames.context_, bufferSize,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        } catch (const std::runtime_error& error) {
            std::cerr << "Using host vertex buffers: " << error.what() << '\n';
            return;
        }
        frames.context_->copyBuffer(vertexBuffer->handle(), resident->handle(), bufferSize);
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
        std::any_of(candidate.vertices.begin(), candidate.vertices.end(), [](const auto& b) { return !b; })) {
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
            {std::move(uploads.vertexBuffers_), std::move(uploads.indexBuffer_), std::move(uploads.residentVertices)}});
    }
    uploads.vertexBuffers_ = std::move(candidate.vertices);
    uploads.indexBuffer_ = std::move(candidate.indices);
    uploads.residentVertices = std::move(candidate.residentVertices);
    uploads.verticesPatched = false;
}

void VulkanRenderer::uploadGrass(const RenderPacket& packet) {
    const auto instances = packet.grassInstances;
    auto& frame = uploads.grassFrameBuffers_[frames.currentFrame_];
    if (instances.empty()) {
        frame.totalInstances = 0;
        frame.pendingUploadBytes = 0;
        frame.predictedCount = 0;
        frame.lodSpans = {};
        frame.lodSpansContiguous = false;
        frame.stagedRevision = packet.grassRevision;
        frame.uploadedRevision = packet.grassRevision;
        return;
    }

    constexpr auto hostMemory =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (!uploads.grassIndexBuffer_) {
        constexpr VkDeviceSize indexBytes = sizeof(kGrassIndices);
        Buffer indexStaging(
            *frames.context_, indexBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, hostMemory
        );
        indexStaging.upload(kGrassIndices.data(), indexBytes);
        uploads.grassIndexBuffer_ = std::make_unique<Buffer>(
            *frames.context_,
            indexBytes,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
        );
        frames.context_->copyBuffer(indexStaging.handle(), uploads.grassIndexBuffer_->handle(), indexBytes);
    }

    if (frame.stagedRevision == packet.grassRevision) {
        // This slot's fence is complete. Its staging memory is idle while
        // rendering from the device copy, so prepare a bounded prefix there.
        if (frame.pendingUploadBytes || !frame.staging || packet.pendingGrass.empty()) return;
        if (frame.predictedGeneration != packet.pendingGrassGeneration) {
            frame.predictedGeneration = packet.pendingGrassGeneration;
            frame.predictedCount = 0;
        }
        const auto pending = packet.pendingGrass;
        if (pending.size_bytes() > frame.staging->size() || frame.predictedCount >= pending.size()) return;
        const auto chunk = pending.subspan(frame.predictedCount,
            std::min<std::size_t>(65536, pending.size() - frame.predictedCount));
        frame.staging->upload(chunk.data(), chunk.size_bytes(), frame.predictedCount * sizeof(GrassInstance));
        frame.predictedCount += chunk.size();
        return;
    }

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
        frame.predictedCount = 0;
    }
    // A turn, missed revision or scene reload invalidates speculative work.
    // Complete any missing tail before publishing exactly the original stream.
    const bool matches = frame.stagedRevision + 1 == packet.grassRevision &&
        frame.predictedGeneration == packet.grassGeneration && frame.predictedCount <= instances.size();
    const auto tail = instances.subspan(matches ? frame.predictedCount : 0);
    if (!tail.empty()) frame.staging->upload(tail.data(), tail.size_bytes(), size - tail.size_bytes());
    frame.predictedCount = 0;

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
    if (packet.clipFromScene) uploads.uniformBuffers_[frames.currentFrame_]->upload(&packet.camera, sizeof(packet.camera));
    if (packet.preview) {
        if (!hooks.preview) throw std::logic_error("Preview resources not attached");
        const auto& camera = packet.preview->camera;
        hooks.preview->uniforms[frames.currentFrame_]->upload(&camera, sizeof(camera));
    }
    for (const auto& patch : packet.patches) {
        Buffer* buffer = nullptr;
        if (patch.target == VertexTarget::Scene) {
            // Retain the shared copy until retirement for in-flight frames.
            // Skeletal animation continues to update independent frame slots.
            uploads.verticesPatched = true;
            buffer = uploads.vertexBuffers_.at(frames.currentFrame_).get();
        } else if (packet.preview) buffer = hooks.preview->vertices[frames.currentFrame_].get();
        if (!buffer) throw std::logic_error("Missing vertex patch target");
        buffer->upload(patch.vertices.data(), patch.vertices.size_bytes(), patch.firstVertex * sizeof(Vertex));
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
