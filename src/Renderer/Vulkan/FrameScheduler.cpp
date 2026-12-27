#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include <stdexcept>

namespace VulkCore {


const FrameMetrics& FrameScheduler::enableMetrics() {
    if (metrics) return *metrics;
    const auto physical = context_->physicalDevice();
    const auto family = context_->findQueueFamilies(physical).graphicsFamily.value();
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
    const auto bits = families.at(family).timestampValidBits;
    if (bits) {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical, &properties);
        tickMs = properties.limits.timestampPeriod / 1e6;
        timestampMask = UINT64_MAX >> (64 - bits);
        VkQueryPoolCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        info.queryCount = 2 * kMaxFramesInFlight;
        if (vkCreateQueryPool(context_->device(), &info, nullptr, &timestamps) != VK_SUCCESS)
            throw std::runtime_error("Cannot allocate timestamp queries");
    }
    return metrics.emplace();
}

void FrameScheduler::createCommandBuffers() {
    commandBuffers_.resize(kMaxFramesInFlight);

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = context_->commandPool();
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = static_cast<uint32_t>(commandBuffers_.size());

    if (vkAllocateCommandBuffers(context_->device(), &allocInfo, commandBuffers_.data()) != VK_SUCCESS) {
        throw std::runtime_error("failed to allocate command buffers!");
    }
}

void FrameScheduler::createSyncObjects() {
    imageAvailableSemaphores_.resize(kMaxFramesInFlight);
    inFlightFences_.resize(kMaxFramesInFlight);

    VkSemaphoreCreateInfo semaphoreInfo{};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        if (vkCreateSemaphore(context_->device(), &semaphoreInfo, nullptr, &imageAvailableSemaphores_[i]) != VK_SUCCESS ||
            vkCreateFence(context_->device(), &fenceInfo, nullptr, &inFlightFences_[i]) != VK_SUCCESS) {
            throw std::runtime_error("failed to create synchronization objects for a frame!");
        }
    }
    recreatePresentSemaphores();
}

void FrameScheduler::recreatePresentSemaphores() {
    // A frame fence does not cover presentation. Reacquiring the same swap
    // chain image guarantees its previous presentation wait has completed.
    const VkDevice device = context_->device();
    for (const VkSemaphore semaphore : renderFinishedSemaphores_) {
        vkDestroySemaphore(device, semaphore, nullptr);
    }
    renderFinishedSemaphores_.assign(swapChain_->framebuffers().size(), VK_NULL_HANDLE);
    VkSemaphoreCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    for (VkSemaphore& semaphore : renderFinishedSemaphores_) {
        if (vkCreateSemaphore(device, &info, nullptr, &semaphore) != VK_SUCCESS) {
            throw std::runtime_error("failed to create a presentation semaphore!");
        }
    }
}

void FrameScheduler::releaseSync() {
    vkDestroyQueryPool(context_->device(), timestamps, nullptr);
    timestamps = VK_NULL_HANDLE;
    for (size_t i = 0; i < imageAvailableSemaphores_.size(); ++i) {
        vkDestroySemaphore(context_->device(), imageAvailableSemaphores_[i], nullptr);
        vkDestroyFence(context_->device(), inFlightFences_[i], nullptr);
    }
    for (const VkSemaphore semaphore : renderFinishedSemaphores_) {
        vkDestroySemaphore(context_->device(), semaphore, nullptr);
    }
}

std::optional<PresentStatus> FrameScheduler::acquire(FrameTicket& ticket) {
    if (vkWaitForFences(
            context_->device(),
            1,
            &inFlightFences_[currentFrame_],
            VK_TRUE,
            UINT64_MAX
        ) != VK_SUCCESS) {
        throw std::runtime_error("failed to wait for in-flight frame!");
    }

    submissions.signaled(currentFrame_);
    // The slot fence guarantees completion. Do not wait on the GPU again.
    if (recorded[currentFrame_]) {
        std::uint64_t values[2]{};
        if (vkGetQueryPoolResults(context_->device(), timestamps, 2 * currentFrame_, 2,
                sizeof(values), values, sizeof(values[0]), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
            throw std::runtime_error("Frame timestamps unavailable after fence");
        metrics->gpuMs = static_cast<double>((values[1] - values[0]) & timestampMask) * tickMs;
        recorded[currentFrame_] = false;
    }
    const VkResult acquireResult = vkAcquireNextImageKHR(
        context_->device(),
        swapChain_->handle(),
        UINT64_MAX,
        imageAvailableSemaphores_[currentFrame_],
        VK_NULL_HANDLE,
        &ticket.imageIndex
    );

    if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR) {
        return PresentStatus::OutOfDate;
    }
    if (acquireResult != VK_SUCCESS && acquireResult != VK_SUBOPTIMAL_KHR) {
        throw std::runtime_error("failed to acquire swap chain image!");
    }
    submissions.acquired(ticket.imageIndex, renderFinishedSemaphores_.size());
    return std::nullopt;
}

PresentStatus FrameScheduler::present(const FrameTicket& ticket) {
    const auto imageIndex = ticket.imageIndex;
    const bool captureScreenshot = ticket.capture;
    submissions.requireImage(imageIndex);
    if (vkResetFences(context_->device(), 1, &inFlightFences_[currentFrame_]) != VK_SUCCESS) {
        throw std::runtime_error("failed to reset in-flight frame fence!");
    }

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    const VkSemaphore waitSemaphores[] = {imageAvailableSemaphores_[currentFrame_]};
    const VkPipelineStageFlags waitStages[] = {
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT
    };
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = waitSemaphores;
    submitInfo.pWaitDstStageMask = waitStages;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffers_[currentFrame_];
    const VkSemaphore signalSemaphores[] = {renderFinishedSemaphores_[imageIndex]};
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = signalSemaphores;

    if (vkQueueSubmit(context_->graphicsQueue(), 1, &submitInfo, inFlightFences_[currentFrame_]) != VK_SUCCESS) {
        throw std::runtime_error("failed to submit draw command buffer!");
    }

    submissions.submitted(currentFrame_, imageIndex);
    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = signalSemaphores;
    const VkSwapchainKHR swapChains[] = {swapChain_->handle()};
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = swapChains;
    presentInfo.pImageIndices = &imageIndex;

    const VkResult presentResult = vkQueuePresentKHR(context_->presentQueue(), &presentInfo);
    if (captureScreenshot) {
        if (vkWaitForFences(
                context_->device(),
                1,
                &inFlightFences_[currentFrame_],
                VK_TRUE,
                UINT64_MAX
            ) != VK_SUCCESS) {
            throw std::runtime_error("failed to wait for screenshot frame fence!");
        }
    }
    if (captureScreenshot) submissions.signaled(currentFrame_);
    const bool presented = presentResult == VK_SUCCESS || presentResult == VK_SUBOPTIMAL_KHR;
    if (!presented && presentResult != VK_ERROR_OUT_OF_DATE_KHR) {
        throw std::runtime_error("failed to present swap chain image!");
    }
    if (!presented) return PresentStatus::OutOfDate;
    return presentResult == VK_SUCCESS ? PresentStatus::Presented : PresentStatus::Suboptimal;
}

} // namespace VulkCore
