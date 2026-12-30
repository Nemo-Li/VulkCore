#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "ShaderInterface.hpp"
#include "../HdrComposition.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <iostream>
#include <stdexcept>

namespace VulkCore {
using namespace renderer_detail;

void VulkanRenderer::createRenderPass() {
    VkAttachmentDescription colorAttachment{};
    colorAttachment.format = frames.swapChain_->imageFormat();
    colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAttachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAttachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentReference colorAttachmentReference{};
    colorAttachmentReference.attachment = 0;
    colorAttachmentReference.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentDescription depthAttachment{};
    depthAttachment.format = frames.swapChain_->depthFormat();
    depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depthAttachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference depthAttachmentReference{};
    depthAttachmentReference.attachment = 1;
    depthAttachmentReference.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorAttachmentReference;
    subpass.pDepthStencilAttachment = &depthAttachmentReference;

    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.srcAccessMask = 0;
    dependency.dstStageMask =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dependency.dstAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    std::array<VkAttachmentDescription, 2> attachments = {
        colorAttachment,
        depthAttachment
    };

    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
    renderPassInfo.pAttachments = attachments.data();
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = 1;
    renderPassInfo.pDependencies = &dependency;

    if (vkCreateRenderPass(frames.context_->device(), &renderPassInfo, nullptr, &targets.renderPass_) != VK_SUCCESS) {
        throw std::runtime_error("failed to create render pass!");
    }
    if constexpr (!kHdrCompositionEnabled) {
        // Keep the subpass compatible with the existing SDR pipelines and framebuffers.
        for (auto& attachment : attachments) {
            attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        }
        if (vkCreateRenderPass(frames.context_->device(), &renderPassInfo, nullptr, &targets.directSdrRenderPass_) != VK_SUCCESS) {
            vkDestroyRenderPass(frames.context_->device(), targets.renderPass_, nullptr);
            targets.renderPass_ = VK_NULL_HANDLE;
            throw std::runtime_error("failed to create direct SDR render pass");
        }
    }
}

void VulkanRenderer::createSceneRenderResources() {
    VkAttachmentDescription colorAttachment{};
    colorAttachment.format = frames.swapChain_->imageFormat();
    colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentReference colorReference{};
    colorReference.attachment = 0;
    colorReference.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentDescription depthAttachment{};
    depthAttachment.format = frames.swapChain_->depthFormat();
    depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthAttachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference depthReference{};
    depthReference.attachment = 1;
    depthReference.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorReference;
    subpass.pDepthStencilAttachment = &depthReference;

    // Match the swap-chain render pass dependency shape so material pipelines
    // created for that pass remain compatible in this off-screen pass. The
    // explicit barriers after vkCmdEndRenderPass provide the outgoing color
    // and depth visibility needed by the transfer and sampling stages.
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstStageMask =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstAccessMask =
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    const std::array<VkAttachmentDescription, 2> attachments = {
        colorAttachment,
        depthAttachment
    };
    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
    renderPassInfo.pAttachments = attachments.data();
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = 1;
    renderPassInfo.pDependencies = &dependency;
    if (vkCreateRenderPass(frames.context_->device(), &renderPassInfo, nullptr, &targets.sceneRenderPass_) != VK_SUCCESS) {
        throw std::runtime_error("failed to create scene render pass!");
    }

    try {
        // Compatible with the normal snapshot pass, but continue from the
        // shared opaque color and the depth preserved by splitDepth().
        auto loaded = attachments;
        loaded[0].initialLayout = colorReference.layout;
        loaded[1].initialLayout = depthReference.layout;
        loaded[0].loadOp = loaded[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        renderPassInfo.pAttachments = loaded.data();
        if (vkCreateRenderPass(frames.context_->device(), &renderPassInfo, nullptr, &targets.sceneLoadPass_) != VK_SUCCESS)
            throw std::runtime_error("failed to create snapshot continuation pass");
        targets.sceneRenderTargets_.resize(kMaxFramesInFlight);
        for (auto& target : targets.sceneRenderTargets_) {
            createSceneRenderTarget(target, frames.swapChain_->extent(), true);
        }
    } catch (...) {
        destroySceneRenderResources();
        throw;
    }
}

void VulkanRenderer::destroySceneRenderResources() {
    if (!frames.context_) return;
    for (auto& target : targets.sceneRenderTargets_) destroySceneRenderTarget(target);
    targets.sceneRenderTargets_.clear();
    vkDestroyRenderPass(frames.context_->device(), targets.sceneLoadPass_, nullptr);
    targets.sceneLoadPass_ = VK_NULL_HANDLE;
    if (targets.sceneRenderPass_ != VK_NULL_HANDLE) {
        vkDestroyRenderPass(frames.context_->device(), targets.sceneRenderPass_, nullptr);
        targets.sceneRenderPass_ = VK_NULL_HANDLE;
    }
}

void VulkanRenderer::createSceneRenderTarget(SceneRenderTarget& target, VkExtent2D extent, bool sampleDepth) {
    const auto createImage = [&](VkFormat format,
                                 VkImageUsageFlags usage,
                                 VkImage& image,
                                 VkDeviceMemory& memory) {
        VkImageCreateInfo imageInfo{};
        imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = format;
        imageInfo.extent = {extent.width, extent.height, 1};
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = 1;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = usage;
        imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        if (vkCreateImage(frames.context_->device(), &imageInfo, nullptr, &image) != VK_SUCCESS) {
            throw std::runtime_error("failed to create scene render image!");
        }
        try {
            VkMemoryRequirements memoryRequirements{};
            vkGetImageMemoryRequirements(frames.context_->device(), image, &memoryRequirements);

            VkMemoryAllocateInfo allocateInfo{};
            allocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            allocateInfo.allocationSize = memoryRequirements.size;
            allocateInfo.memoryTypeIndex = frames.context_->findMemoryType(
                memoryRequirements.memoryTypeBits,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
            );
            if (vkAllocateMemory(frames.context_->device(), &allocateInfo, nullptr, &memory) != VK_SUCCESS) {
                throw std::runtime_error("failed to allocate scene render image memory!");
            }
            if (vkBindImageMemory(frames.context_->device(), image, memory, 0) != VK_SUCCESS) {
                throw std::runtime_error("failed to bind scene render image memory!");
            }
        } catch (...) {
            if (memory != VK_NULL_HANDLE) {
                vkFreeMemory(frames.context_->device(), memory, nullptr);
                memory = VK_NULL_HANDLE;
            }
            vkDestroyImage(frames.context_->device(), image, nullptr);
            image = VK_NULL_HANDLE;
            throw;
        }
    };

    const auto createImageView = [&](VkImage image, VkFormat format, VkImageAspectFlags aspect) {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = format;
        viewInfo.subresourceRange.aspectMask = aspect;
        viewInfo.subresourceRange.baseMipLevel = 0;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount = 1;

        VkImageView imageView = VK_NULL_HANDLE;
        if (vkCreateImageView(frames.context_->device(), &viewInfo, nullptr, &imageView) != VK_SUCCESS) {
            throw std::runtime_error("failed to create scene render image view!");
        }
        return imageView;
    };

    createImage(
        frames.swapChain_->imageFormat(),
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
            VK_IMAGE_USAGE_SAMPLED_BIT |
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        target.colorImage,
        target.colorMemory
    );
    target.colorImageView = createImageView(
        target.colorImage,
        frames.swapChain_->imageFormat(),
        VK_IMAGE_ASPECT_COLOR_BIT
    );

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.maxAnisotropy = 1.0f;
    samplerInfo.maxLod = 0.0f;
    if (vkCreateSampler(frames.context_->device(), &samplerInfo, nullptr, &target.colorSampler) != VK_SUCCESS) {
        throw std::runtime_error("failed to create scene render sampler!");
    }

    createImage(
        frames.swapChain_->depthFormat(),
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
            (sampleDepth ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT : 0u),
        target.depthImage,
        target.depthMemory
    );
    target.depthImageView = createImageView(
        target.depthImage,
        frames.swapChain_->depthFormat(),
        VK_IMAGE_ASPECT_DEPTH_BIT
    );

    if (sampleDepth) {
        VkSamplerCreateInfo depthSamplerInfo{};
        depthSamplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        depthSamplerInfo.magFilter = VK_FILTER_NEAREST;
        depthSamplerInfo.minFilter = VK_FILTER_NEAREST;
        depthSamplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        depthSamplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        depthSamplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        depthSamplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        depthSamplerInfo.maxAnisotropy = 1.0f;
        depthSamplerInfo.maxLod = 0.0f;
        if (vkCreateSampler(
                frames.context_->device(),
                &depthSamplerInfo,
                nullptr,
                &target.depthSampler
            ) != VK_SUCCESS) {
            throw std::runtime_error("failed to create scene depth sampler!");
        }
    }

    const std::array<VkImageView, 2> framebufferAttachments = {
        target.colorImageView,
        target.depthImageView
    };
    VkFramebufferCreateInfo framebufferInfo{};
    framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    framebufferInfo.renderPass = targets.sceneRenderPass_;
    framebufferInfo.attachmentCount = static_cast<uint32_t>(framebufferAttachments.size());
    framebufferInfo.pAttachments = framebufferAttachments.data();
    framebufferInfo.width = extent.width;
    framebufferInfo.height = extent.height;
    framebufferInfo.layers = 1;
    if (vkCreateFramebuffer(
            frames.context_->device(),
            &framebufferInfo,
            nullptr,
            &target.framebuffer
        ) != VK_SUCCESS) {
        throw std::runtime_error("failed to create scene render framebuffer!");
    }
}

void VulkanRenderer::destroySceneRenderTarget(SceneRenderTarget& target) {
    if (target.framebuffer != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(frames.context_->device(), target.framebuffer, nullptr);
    }
    if (target.colorSampler != VK_NULL_HANDLE) {
        vkDestroySampler(frames.context_->device(), target.colorSampler, nullptr);
    }
    if (target.depthSampler != VK_NULL_HANDLE) {
        vkDestroySampler(frames.context_->device(), target.depthSampler, nullptr);
    }
    if (target.colorImageView != VK_NULL_HANDLE) {
        vkDestroyImageView(frames.context_->device(), target.colorImageView, nullptr);
    }
    if (target.depthImageView != VK_NULL_HANDLE) {
        vkDestroyImageView(frames.context_->device(), target.depthImageView, nullptr);
    }
    if (target.colorImage != VK_NULL_HANDLE) {
        vkDestroyImage(frames.context_->device(), target.colorImage, nullptr);
    }
    if (target.depthImage != VK_NULL_HANDLE) {
        vkDestroyImage(frames.context_->device(), target.depthImage, nullptr);
    }
    if (target.colorMemory != VK_NULL_HANDLE) {
        vkFreeMemory(frames.context_->device(), target.colorMemory, nullptr);
    }
    if (target.depthMemory != VK_NULL_HANDLE) {
        vkFreeMemory(frames.context_->device(), target.depthMemory, nullptr);
    }
    target = {};
}

void VulkanRenderer::createSunShadowResources() {
#ifdef VULKCORE_OHOS
    // Terrain would otherwise be submitted again for each cascade.
    return;
#endif
    const VkDevice device = frames.context_->device();
    const VkPhysicalDevice physicalDevice = frames.context_->physicalDevice();
    constexpr std::uint32_t tileSize = 1536;
    constexpr VkImageUsageFlags usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkPhysicalDeviceProperties deviceProperties{};
    vkGetPhysicalDeviceProperties(physicalDevice, &deviceProperties);
    for (const VkFormat candidate : {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM}) {
        VkImageFormatProperties properties{};
        if (vkGetPhysicalDeviceImageFormatProperties(physicalDevice, candidate, VK_IMAGE_TYPE_2D,
                VK_IMAGE_TILING_OPTIMAL, usage, 0, &properties) == VK_SUCCESS) {
            const auto& limits = deviceProperties.limits;
            targets.sunShadowTileSize_ = std::min({tileSize, properties.maxExtent.width / 2,
                properties.maxExtent.height / 2, limits.maxFramebufferWidth / 2,
                limits.maxFramebufferHeight / 2});
            if (targets.sunShadowTileSize_ >= 256) {
                format = candidate;
                break;
            }
        }
    }
    if (format == VK_FORMAT_UNDEFINED) {
        std::cerr << "warning: sampled depth format unavailable for sun shadows\n";
        return;
    }

    const auto check = [](VkResult result) {
        if (result != VK_SUCCESS) throw std::runtime_error("failed to allocate sun shadow resources");
    };
    try {
        VkAttachmentDescription attachment{};
        attachment.format = format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        const VkAttachmentReference depth{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.pDepthStencilAttachment = &depth;
        // The frame fence covers the previous use of this atlas. This dependency makes all
        // early and late depth writes and the layout transition visible to scene receivers.
        const std::array dependencies{
            VkSubpassDependency{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                0, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, 0},
            VkSubpassDependency{0, VK_SUBPASS_EXTERNAL,
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                VK_ACCESS_SHADER_READ_BIT, 0}
        };
        VkRenderPassCreateInfo passInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        passInfo.attachmentCount = 1;
        passInfo.pAttachments = &attachment;
        passInfo.subpassCount = 1;
        passInfo.pSubpasses = &subpass;
        passInfo.dependencyCount = static_cast<std::uint32_t>(dependencies.size());
        passInfo.pDependencies = dependencies.data();
        check(vkCreateRenderPass(device, &passInfo, nullptr, &targets.sunShadowRenderPass_));

        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW =
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        check(vkCreateSampler(device, &samplerInfo, nullptr, &targets.sunShadowSampler_));

        const std::uint32_t size = targets.sunShadowTileSize_ * 2;
        for (auto& target : targets.sunShadowTargets_) {
            VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            imageInfo.imageType = VK_IMAGE_TYPE_2D;
            imageInfo.format = format;
            imageInfo.extent = {size, size, 1};
            imageInfo.mipLevels = imageInfo.arrayLayers = 1;
            imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
            imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
            imageInfo.usage = usage;
            check(vkCreateImage(device, &imageInfo, nullptr, &target.image));

            VkMemoryRequirements requirements{};
            vkGetImageMemoryRequirements(device, target.image, &requirements);
            VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocate.allocationSize = requirements.size;
            allocate.memoryTypeIndex = frames.context_->findMemoryType(requirements.memoryTypeBits,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            check(vkAllocateMemory(device, &allocate, nullptr, &target.memory));
            check(vkBindImageMemory(device, target.image, target.memory, 0));

            VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            viewInfo.image = target.image;
            viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
            viewInfo.format = format;
            viewInfo.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
            check(vkCreateImageView(device, &viewInfo, nullptr, &target.view));

            VkFramebufferCreateInfo framebufferInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            framebufferInfo.renderPass = targets.sunShadowRenderPass_;
            framebufferInfo.attachmentCount = 1;
            framebufferInfo.pAttachments = &target.view;
            framebufferInfo.width = framebufferInfo.height = size;
            framebufferInfo.layers = 1;
            check(vkCreateFramebuffer(device, &framebufferInfo, nullptr, &target.framebuffer));
        }
    } catch (const std::exception& error) {
        destroySunShadowResources();
        std::cerr << "warning: " << error.what() << '\n';
    }
}

void VulkanRenderer::destroySunShadowResources() {
    const VkDevice device = frames.context_->device();
    vkDestroyPipeline(device, targets.sunShadowParticlePipeline_, nullptr);
    targets.sunShadowParticlePipeline_ = VK_NULL_HANDLE;
    for (auto& target : targets.sunShadowTargets_) {
        vkDestroyFramebuffer(device, target.framebuffer, nullptr);
        vkDestroyImageView(device, target.view, nullptr);
        vkDestroyImage(device, target.image, nullptr);
        vkFreeMemory(device, target.memory, nullptr);
        target = {};
    }
    vkDestroySampler(device, targets.sunShadowSampler_, nullptr);
    vkDestroyRenderPass(device, targets.sunShadowRenderPass_, nullptr);
    targets.sunShadowSampler_ = VK_NULL_HANDLE;
    targets.sunShadowRenderPass_ = VK_NULL_HANDLE;
    targets.sunShadowTileSize_ = 0;
}

VkDescriptorImageInfo VulkanRenderer::sunShadowImageInfo(std::uint32_t frame) const {
    if (targets.sunShadowRenderPass_) {
        return {targets.sunShadowSampler_, targets.sunShadowTargets_[frame].view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    }
    return {uploads.fallbackTexture_->sampler(), uploads.fallbackTexture_->imageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
}

void VulkanRenderer::configureHdrComposition(const HdrSettings& settings, bool realtimePost) {
    targets.hdrComposition_.reset();
    if constexpr (!kHdrCompositionEnabled) return;
    if (!settings.enabled && !realtimePost) return;
    if (!HdrComposition::supported(*frames.context_)) {
        std::cerr << "warning: FP16 HDR blending is unavailable, using the legacy pipeline\n";
        return;
    }
    targets.hdrComposition_ = std::make_unique<HdrComposition>(
        *frames.context_, *frames.swapChain_, settings, uploads.uniformBuffers_,
        [this](const char* name) { return shaderModule(name); }, realtimePost, targets.sceneRenderTargets_
    );
    if (hdrSkyboxPipeline_ == VK_NULL_HANDLE) {
        const VkRenderPass pass = targets.hdrComposition_->geometryPass();
        hdrSkyboxPipeline_ = createSkyboxPipeline(pass);
        hdrParticleAlphaPipeline_ = createParticlePipeline(false, pass);
        hdrParticleAdditivePipeline_ = createParticlePipeline(true, pass);
    }
}

} // namespace VulkCore
