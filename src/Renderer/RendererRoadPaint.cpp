#include "RendererImplementation.hpp"

#include "vulkcore/Terrain/Terrain.hpp"

namespace VulkCore {

bool Renderer::terrainEditorActive() const {
#ifdef VULKCORE_DESKTOP_EDITOR
#ifdef VULKCORE_HAS_EFFECT_EDITOR
    if (effectEditorSelected_) return false;
#endif
    return mode_ == Mode::Scene && toolUiVisible() && editor_.sceneEditMode_ && terrainScene_ &&
        editor_.sceneEditTool_ != DesktopEditor::SceneEditTool::SelectTransform && fixedFrameOutput_.empty();
#else
    return false;
#endif
}

void Renderer::bindRoadIndex(std::uint32_t frame, std::size_t materialCount) {
    const auto& buffer = *roadFrameBuffers_[frame].buffer;
    const VkDescriptorBufferInfo info{buffer.handle(), 0, buffer.size()};
    for (std::size_t i = 0; i < materialCount; ++i) {
        const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr,
            descriptorSets_[frame * materialCount + i], kTerrainRoadBinding, 0, 1,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &info, nullptr};
        vkUpdateDescriptorSets(context_->device(), 1, &write, 0, nullptr);
    }
}

void Renderer::updateRoadIndex() {
    const bool useRoadLayout =
#ifndef VULKCORE_OHOS
        terrainScene_ && terrainScene_->hasRoadMesh();
#else
        false;
#endif
    const auto revision = useRoadLayout
        ? (0x8000000000000000ull + terrainScene_->roadRevision())
        : roadPaint_.revision();
    if (roadIndexRevision_ != revision) {
        roadIndex_ = useRoadLayout
            ? terrainScene_->buildRoadGpuIndex()
            : roadPaint_.buildGpuIndex();
        roadIndexRevision_ = revision;
    }
}

void Renderer::uploadRoadIndex(const RenderPacket& packet) {
    auto& frame = roadFrameBuffers_[currentFrame_];
    if (frame.revision == packet.roadRevision || packet.roadIndex.empty()) return;
    const VkDeviceSize size = packet.roadIndex.size_bytes();
    // This frame's fence has completed. Other frames keep their own snapshots.
    if (frame.buffer->size() < size) {
        frame.buffer = std::make_unique<Buffer>(*context_, size + size / 2,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        bindRoadIndex(currentFrame_, packet.materials.size());
    }
    frame.buffer->upload(packet.roadIndex.data(), size);
    frame.revision = packet.roadRevision;
}

} // namespace VulkCore
