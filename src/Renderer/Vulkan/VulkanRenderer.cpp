#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "ShaderInterface.hpp"
#include "../HdrComposition.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <iostream>
#include <stdexcept>
#include "vulkcore/Platform/Window.hpp"

namespace VulkCore {
using namespace renderer_detail;

VulkanRenderer::VulkanRenderer() = default;

void VulkanRenderer::initialize(Window* window) {
    frames.context_ = std::make_unique<VulkanContext>(window);
    frames.swapChain_ = std::make_unique<SwapChain>(*frames.context_);

    createRenderPass();
    createSceneRenderResources();
    createSunShadowResources();
    createDescriptorSetLayout();
    createGraphicsPipeline();
    createPostProcessPipeline();
    skyboxPipeline_ = createSkyboxPipeline(targets.sceneRenderPass_);
    createBoundingBoxPipeline();
    createParticlePipelines();
    createGrassComputePipeline();
    frames.swapChain_->createFramebuffers(targets.renderPass_);
}

VulkanRenderer::~VulkanRenderer() {
    if (!frames.context_) return;
    vkDeviceWaitIdle(frames.context_->device());
    targets.hdrComposition_.reset();
    if (frames.swapChain_) frames.swapChain_->cleanupFramebuffers();
    destroySceneRenderResources();
    uploads.screenshotBuffer_.reset();
    uploads.uniformBuffers_.clear();
    uploads.materialTextures_.clear();
    uploads.normalTextures_.clear();
    uploads.specularTextures_.clear();
    uploads.alphaMaskTextures_.clear();
    uploads.terrainAlbedoLayers_.reset();
    uploads.terrainMaterialMaps_.reset();
    uploads.terrainWaterPalette_.reset();
    uploads.terrainWaterWaves_.reset();
    uploads.terrainMacroAlbedo_.reset();
    uploads.terrainRockCoverage_.reset();
    uploads.terrainRoadMaterialLayers_ = glm::ivec3(-1);
    uploads.terrainMeadowRockLayers_ = glm::ivec3(-1);
    uploads.fallbackTerrainLayers_.reset();
    uploads.particleTextures_.clear();
    uploads.skyboxTexture_.reset();
    uploads.skyCloudFields_.reset();
    uploads.terrainGrass_ = {};
    uploads.fallbackTexture_.reset();
    uploads.fallbackNormalTexture_.reset();
    uploads.indexBuffer_.reset();
    uploads.grassIndexBuffer_.reset();
    destroyGrassComputeResources();
    for (auto& frame : uploads.roadFrameBuffers_) frame.buffer.reset();
    uploads.vertexBuffers_.clear();
    uploads.residentVertices.reset();
    for (auto& buffer : uploads.playerAfterimageBuffers_) buffer.reset();
    for (auto& buffer : uploads.sliceBuffers) buffer.reset();
    uploads.particleVertexBuffers_.clear();
    uploads.boundingBoxVertexBuffers_.clear();

    frames.releaseSync();
    for (const auto& [key, pipeline] : nodeGraphicsPipelines_) {
        (void)key;
        if (pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(frames.context_->device(), pipeline, nullptr);
        }
    }
    for (const auto& [key, pipeline] : nodeComputePipelines_) {
        (void)key;
        if (pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(frames.context_->device(), pipeline, nullptr);
        }
    }
    if (graphicsPipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(frames.context_->device(), graphicsPipeline_, nullptr);
    }
    if (boundingBoxPipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(frames.context_->device(), boundingBoxPipeline_, nullptr);
    }
    if (particleAlphaPipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(frames.context_->device(), particleAlphaPipeline_, nullptr);
    }
    if (particleAdditivePipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(frames.context_->device(), particleAdditivePipeline_, nullptr);
    }
    if (postProcessPipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(frames.context_->device(), postProcessPipeline_, nullptr);
    }
    for (VkPipeline pipeline : {
             hdrSkyboxPipeline_, hdrParticleAlphaPipeline_, hdrParticleAdditivePipeline_
         }) {
        vkDestroyPipeline(frames.context_->device(), pipeline, nullptr);
    }
    if (skyboxPipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(frames.context_->device(), skyboxPipeline_, nullptr);
    }
    destroySunShadowResources();
    if (pipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(frames.context_->device(), pipelineLayout_, nullptr);
    }
    for (const auto& [shaderName, shaderModuleHandle] : shaderModules_) {
        (void)shaderName;
        if (shaderModuleHandle != VK_NULL_HANDLE) {
            vkDestroyShaderModule(frames.context_->device(), shaderModuleHandle, nullptr);
        }
    }
    if (descriptorPool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(frames.context_->device(), descriptorPool_, nullptr);
    }
    if (descriptorSetLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(frames.context_->device(), descriptorSetLayout_, nullptr);
    }
    vkDestroyRenderPass(frames.context_->device(), targets.directSdrRenderPass_, nullptr);
    if (targets.renderPass_ != VK_NULL_HANDLE) {
        vkDestroyRenderPass(frames.context_->device(), targets.renderPass_, nullptr);
    }
}

FramePlan VulkanRenderer::plan(const RenderPacket& packet, bool capture) const {
    const auto post = !kHdrCompositionEnabled && options.postEffect == kBloomDemoIndex ? 0u : options.postEffect;
    return chooseFramePlan(packet.loading, targets.hdrComposition_ != nullptr, targets.directSdrRenderPass_ != VK_NULL_HANDLE,
        packet.needsOpaqueSnapshot, post, packet.preview.has_value(), capture);
}

PresentStatus VulkanRenderer::submitFrame(const FrameTicket& ticket, const RenderPacket& packet, const FramePlan& plan) {
    const auto imageIndex = ticket.imageIndex;
    const bool captureScreenshot = ticket.capture;
    frames.submissions.requireImage(imageIndex);
    collectRetiredMeshes();
    if (!packet.loading) uploadFrame(packet);
    if (vkResetCommandBuffer(frames.commandBuffers_[frames.currentFrame_], 0) != VK_SUCCESS) {
        throw std::runtime_error("failed to reset command buffer!");
    }
    FrameMetrics::Clock::time_point start;
    if (frames.metrics) start = FrameMetrics::Clock::now();
    recordCommandBuffer(frames.commandBuffers_[frames.currentFrame_], imageIndex, captureScreenshot, packet, plan);
    if (frames.metrics) frames.metrics->recordMs = FrameMetrics::elapsedMs(start);
    const auto status = frames.present(ticket);
    if (captureScreenshot) {
        try {
            saveScreenshot(options.output);
        } catch (const std::exception& error) {
            if (!options.output.empty()) throw;
            screenshotStatus_ = "Screenshot failed: " + std::string(error.what());
            std::cerr << "Warning: " << screenshotStatus_ << '\n';
        }
        if (!options.output.empty()) {
            logGrassCullDiagnostics(frames.currentFrame_);
        }
    }
    if (status != PresentStatus::Presented || frames.framebufferResized_) {
        frames.framebufferResized_ = false;
        recreateSwapChain();
    }
    frames.currentFrame_ = (frames.currentFrame_ + 1) % kMaxFramesInFlight;
    return status;
}

void VulkanRenderer::recreateSwapChain() {
    int width = 0;
    int height = 0;
    framebufferSize(frames.context_->window(), &width, &height);
#ifdef VULKCORE_OHOS
    // Surface lifecycle is owned by XComponent; never block its callback thread.
    if (width == 0 || height == 0) return;
#else
    while (width == 0 || height == 0) {
        if (windowShouldClose(frames.context_->window())) {
            return;
        }
        waitWindowEvents();
        framebufferSize(frames.context_->window(), &width, &height);
    }
#endif

    frames.context_->waitIdle();
    frames.submissions.idle();
    collectRetiredMeshes();
    hooks.beforeResize();
    targets.hdrComposition_.reset();
    destroySceneRenderResources();
    frames.swapChain_->recreate(targets.renderPass_);
    frames.recreatePresentSemaphores();
    createSceneRenderResources();
    hooks.afterResize(static_cast<std::uint32_t>(frames.swapChain_->framebuffers().size()));
    ++swapchainGeneration;
}

} // namespace VulkCore
