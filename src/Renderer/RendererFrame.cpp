#include "vulkcore/Renderer/Renderer.hpp"
#include "RendererPrivate.hpp"
#include <imgui.h>
#include <iostream>
#include <utility>
#include "HdrComposition.hpp"

namespace VulkCore {
using namespace renderer_detail;

void Renderer::captureTransitionFrame(float progress, float time, const std::filesystem::path& output, bool castQ) {
    if (castQ && (!playerController_.active() || !playerSkillEffects_[static_cast<std::size_t>(PlayerSkill::Q)]))
        throw std::invalid_argument("--cast-q requires a player with a bound Q effect");
    struct ResetCapture {
        std::filesystem::path& output;
        bool& cast;
        ~ResetCapture() {
            output.clear();
            cast = false;
        }
    } reset{fixedFrameOutput_, captureQ_};
    captureQ_ = castQ;
    fixedFrameOutput_ = output;
    ImGui::GetIO().IniFilename = nullptr;
    if (!gpu_.frames.swapChain_->supportsTransferSource()) {
        throw std::runtime_error("capture requires swap-chain image readback");
    }
    transitionPlayer_.seek(progress);
    transitionPlayer_.flowTime = time;
    if (!drawFrame()) throw std::runtime_error("failed to present the captured frame");
    if (castQ) {
        std::cout << "Q capture: cuts=" << sword_.pieces.size() << " vertices=" << sword_.vertices.size() << '\n';
    }
    if (terrainDrawCandidates_ != 0) {
        std::cout << "Terrain chunks queued: " << terrainDrawCandidates_ - terrainDrawCulled_
                  << '/' << terrainDrawCandidates_ << " (" << terrainDrawCulled_ << " culled)\n";
    }
}

std::optional<PresentStatus> Renderer::acquireFrame(FrameTicket& ticket) {
#ifdef VULKCORE_OHOS
    int width = 0, height = 0;
    framebufferSize(gpu_.frames.context_->window(), &width, &height);
    if (width <= 0 || height <= 0) return PresentStatus::Suspended;
    // Update the swapchain, scene targets and projection before drawing into a
    // changed XComponent, rather than presenting one frame at the old ratio.
    if (gpu_.frames.framebufferResized_) {
        gpu_.recreateSwapChain();
        gpu_.frames.framebufferResized_ = false;
    }
#endif
    auto skip = gpu_.frames.acquire(ticket);
    if (skip == PresentStatus::OutOfDate) gpu_.recreateSwapChain();
    return skip;
}

bool Renderer::prepareCapture() {
    const bool screenshotPressed = keyPressed(gpu_.frames.context_->window(), Key::Screenshot);
    const bool screenshotRequested = !fixedFrameOutput_.empty() ||
        std::exchange(screenshotFromToolbar_, false) || (screenshotPressed && !screenshotKeyDown_);
    screenshotKeyDown_ = screenshotPressed;
    const bool captureScreenshot = screenshotRequested && gpu_.frames.swapChain_->supportsTransferSource();
    if (screenshotRequested && !gpu_.frames.swapChain_->supportsTransferSource()) {
        gpu_.screenshotStatus_ = "Screenshot unavailable: swap chain does not support readback";
        std::cerr << "Warning: " << gpu_.screenshotStatus_ << '\n';
    }
    if (captureScreenshot) gpu_.prepareReadback(!fixedFrameOutput_.empty());
    return captureScreenshot;
}

PresentStatus Renderer::submitFrame(FrameTicket&& ticket, const RenderPacket& packet) {
    ImGui::Render();
    auto& options = gpu_.options;
    options.output = fixedFrameOutput_;
    if (!packet.loading) {
        options.hdr = gpu_.targets.hdrComposition_ ? realtimeHdrSettings(false) : hdrSettings_;
        options.afterBloom = gpu_.targets.hdrComposition_ && hasActiveRealtimePost(true);
        options.skybox = skyboxEnabled_;
        options.postEffect = postProcessEffect_;
        options.strength = postProcessStrength_;
        options.parameter = postProcessParameter_;
        options.split = postProcessSplitView_;
        options.splitPosition = postProcessSplitPosition_;
    }
    const auto plan = gpu_.plan(packet, ticket.capture);
    if (!packet.loading && !fixedFrameOutput_.empty()) {
        std::cout << "Backend shadows=" << gpu_.targets.sunShadowsActive_ << " effects=" << options.effects.size()
                  << " generation=" << gpu_.swapchainGeneration << '\n';
        logCapture(plan.path == FramePath::Hdr, plan.path == FramePath::DirectSdr,
            plan.snapshot, plan.postEffect, static_cast<std::uint32_t>(packet.materials.size()));
        std::cout << "Frame patches=" << packet.patches.size() << " skinned=" << packet.skinning.size()
                  << " particles=" << packet.particles.size()
                  << " preview=" << (packet.preview ? packet.preview->draws.size() : 0) << '\n';
    }
    const auto result = gpu_.submitFrame(ticket, packet, plan);
    options.effects.clear();
    return result;
}

} // namespace VulkCore
