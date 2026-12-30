#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "ShaderInterface.hpp"
#include "../HdrComposition.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <iostream>
#include <stdexcept>
#include "vulkcore/Utils/Screenshot.hpp"
#include <ctime>
#include <iomanip>
#include <sstream>

namespace VulkCore {
using namespace renderer_detail;

const char* grassLodDiagnosticName(std::size_t slot) {
    switch (slot) {
        case static_cast<std::size_t>(GrassLod::NearMesh): return "LOD0 NearMesh";
        case static_cast<std::size_t>(GrassLod::CrossCard): return "LOD1 CrossCard";
        case static_cast<std::size_t>(GrassLod::FlowerCard): return "LOD3 FlowerCard";
        case static_cast<std::size_t>(GrassLod::YellowFlowerCard): return "LOD4 YellowFlowerCard";
        case static_cast<std::size_t>(GrassLod::TerrainDetail): return "LOD5 TerrainDetail";
        case static_cast<std::size_t>(GrassLod::DistantWoods): return "LOD6 DistantWoods";
        default: return "Unknown";
    }
}
void VulkanRenderer::ensureScreenshotBuffer() {
    const VkExtent2D extent = frames.swapChain_->extent();
    if (extent.width == 0 || extent.height == 0) {
        throw std::runtime_error("cannot capture a zero-sized swap chain image");
    }

    const VkDeviceSize requiredSize =
        static_cast<VkDeviceSize>(extent.width) *
        static_cast<VkDeviceSize>(extent.height) * 4u;
    if (uploads.screenshotBuffer_ != nullptr && uploads.screenshotBufferSize_ >= requiredSize) {
        return;
    }

    uploads.screenshotBuffer_ = std::make_unique<Buffer>(
        *frames.context_,
        requiredSize,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );
    uploads.screenshotBufferSize_ = requiredSize;
}

void VulkanRenderer::recordScreenshotCopy(VkCommandBuffer commandBuffer, uint32_t imageIndex) {
    if (uploads.screenshotBuffer_ == nullptr) {
        throw std::runtime_error("screenshot buffer has not been initialized");
    }

    const VkExtent2D extent = frames.swapChain_->extent();
    VkImageMemoryBarrier imageToTransfer{};
    imageToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    imageToTransfer.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    imageToTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    imageToTransfer.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    imageToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    imageToTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    imageToTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    imageToTransfer.image = frames.swapChain_->image(imageIndex);
    imageToTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    imageToTransfer.subresourceRange.levelCount = 1;
    imageToTransfer.subresourceRange.layerCount = 1;

    vkCmdPipelineBarrier(
        commandBuffer,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        0,
        0,
        nullptr,
        0,
        nullptr,
        1,
        &imageToTransfer
    );

    VkBufferImageCopy copyRegion{};
    copyRegion.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copyRegion.imageSubresource.layerCount = 1;
    copyRegion.imageExtent = {extent.width, extent.height, 1};
    vkCmdCopyImageToBuffer(
        commandBuffer,
        frames.swapChain_->image(imageIndex),
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        uploads.screenshotBuffer_->handle(),
        1,
        &copyRegion
    );

    VkImageMemoryBarrier imageToPresent{};
    imageToPresent.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    imageToPresent.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    imageToPresent.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    imageToPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    imageToPresent.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    imageToPresent.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    imageToPresent.image = frames.swapChain_->image(imageIndex);
    imageToPresent.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    imageToPresent.subresourceRange.levelCount = 1;
    imageToPresent.subresourceRange.layerCount = 1;

    vkCmdPipelineBarrier(
        commandBuffer,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
        0,
        0,
        nullptr,
        0,
        nullptr,
        1,
        &imageToPresent
    );
}

void VulkanRenderer::saveScreenshot(const std::filesystem::path& output) {
    if (uploads.screenshotBuffer_ == nullptr) {
        throw std::runtime_error("screenshot buffer has not been initialized");
    }

    const VkExtent2D extent = frames.swapChain_->extent();
    const std::size_t pixelCount =
        static_cast<std::size_t>(extent.width) * static_cast<std::size_t>(extent.height);
    const std::size_t byteCount = pixelCount * 4u;
    std::vector<std::uint8_t> sourcePixels(byteCount);
    uploads.screenshotBuffer_->download(sourcePixels.data(), byteCount);

    const VkFormat format = frames.swapChain_->imageFormat();
    const bool isBgra =
        format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM;
    const bool isRgba =
        format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_R8G8B8A8_UNORM;
    if (!isBgra && !isRgba) {
        throw std::runtime_error("unsupported swap chain format for screenshot");
    }

    std::vector<std::uint8_t> rgbaPixels(byteCount);
    if (isRgba) {
        rgbaPixels = std::move(sourcePixels);
    } else {
        for (std::size_t index = 0; index < pixelCount; ++index) {
            const std::size_t offset = index * 4u;
            rgbaPixels[offset + 0] = sourcePixels[offset + 2];
            rgbaPixels[offset + 1] = sourcePixels[offset + 1];
            rgbaPixels[offset + 2] = sourcePixels[offset + 0];
            rgbaPixels[offset + 3] = sourcePixels[offset + 3];
        }
    }

    if (!output.empty()) {
        writeRgbaPng(output, extent.width, extent.height, rgbaPixels);
        return;
    }
    const std::filesystem::path directory =
        std::filesystem::current_path() / "screenshots";
    std::filesystem::create_directories(directory);

    const auto now = std::chrono::system_clock::now();
    const std::time_t timestamp = std::chrono::system_clock::to_time_t(now);
    std::tm localTime{};
#ifdef _WIN32
    if (localtime_s(&localTime, &timestamp) != 0) {
#else
    if (!localtime_r(&timestamp, &localTime)) {
#endif
        throw std::runtime_error("failed to determine screenshot timestamp");
    }

    std::ostringstream filename;
    filename << "vulkcore_"
             << std::put_time(&localTime, "%Y%m%d_%H%M%S")
             << "_" << screenshotSequence_++ << ".png";
    const std::filesystem::path path = directory / filename.str();
    writeRgbaPng(path, extent.width, extent.height, rgbaPixels);
    const std::filesystem::path absolutePath = std::filesystem::absolute(path);
    screenshotStatus_ = "Screenshot saved: " + absolutePath.string();
    std::cerr << screenshotStatus_ << '\n';
}

void VulkanRenderer::logGrassCullDiagnostics(std::uint32_t frameIndex) const {
    if (frameIndex >= uploads.grassFrameBuffers_.size()) return;
    const auto& frame = uploads.grassFrameBuffers_[frameIndex];
    if (!frame.lastFrameComputeActive || !uploads.grassIndirectReadbackBuffer_) return;

    std::array<VkDrawIndexedIndirectCommand, kGrassLodSlotCount> cmds{};
    uploads.grassIndirectReadbackBuffer_->download(cmds.data(), sizeof(cmds));

    std::uint64_t totalOriginal = 0;
    std::uint64_t totalSurviving = 0;
    for (std::size_t slot = 0; slot < kGrassLodSlotCount; ++slot) {
        if (!frame.lastFrameActiveLods[slot] || frame.lodSpans[slot].instanceCount == 0) continue;
        totalOriginal += frame.lodSpans[slot].instanceCount;
        totalSurviving += cmds[slot].instanceCount;
    }
    const double totalCullPct = totalOriginal > 0
        ? 100.0 * static_cast<double>(totalOriginal - totalSurviving) / static_cast<double>(totalOriginal)
        : 0.0;
    std::cout << std::fixed << std::setprecision(2)
              << "Grass GPU compute culling: " << totalSurviving << '/' << totalOriginal
              << " surviving (" << totalCullPct << "% culled), indirect draw calls: "
              << frame.lastFrameIndirectDrawCalls << '\n';
    for (std::size_t slot = 0; slot < kGrassLodSlotCount; ++slot) {
        const std::uint32_t orig = frame.lodSpans[slot].instanceCount;
        if (!frame.lastFrameActiveLods[slot] || orig == 0) continue;
        const std::uint32_t surv = cmds[slot].instanceCount;
        const double pct = 100.0 * static_cast<double>(orig - surv) / static_cast<double>(orig);
        std::cout << "  " << grassLodDiagnosticName(slot) << ": " << surv << '/' << orig
                  << " (" << pct << "% culled)\n";
    }
}

void VulkanRenderer::prepareReadback(bool diagnostics) {
    ensureScreenshotBuffer();
    if (diagnostics && grassComputeEnabled_ && !uploads.grassIndirectReadbackBuffer_) {
        uploads.grassIndirectReadbackBuffer_ = std::make_unique<Buffer>(
            *frames.context_,
            sizeof(VkDrawIndexedIndirectCommand) * kGrassLodSlotCount,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
        );
    }
}

} // namespace VulkCore
