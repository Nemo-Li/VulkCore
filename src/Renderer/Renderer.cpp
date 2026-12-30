#include "vulkcore/Platform/Window.hpp"

#include "HdrComposition.hpp"
#include "SceneLoadTask.hpp"

#ifdef VULKCORE_HAS_EFFECT_EDITOR
#include "../Platform/EffectEditorView.hpp"
#endif

#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Renderer/Renderer.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

#include <stdexcept>
#include <imgui.h>
#include <backends/imgui_impl_vulkan.h>

#include "vulkcore/Renderer/Buffer.hpp"
#include "vulkcore/Renderer/SwapChain.hpp"
#include "vulkcore/Renderer/Texture.hpp"
#include "vulkcore/Renderer/VulkanContext.hpp"

namespace VulkCore {

Renderer::Renderer(
    Window* window,
    const std::filesystem::path& startupScene,
    bool hideTools,
    const std::function<void()>& onSceneLoading,
    Mode mode
)
    : window_(window), mode_(mode), startTime_(std::chrono::steady_clock::now()) {
    if (window == nullptr) {
        throw std::invalid_argument("Renderer requires a valid platform window!");
    }


    physicsWorld_ = std::make_unique<PhysicsWorld>();
    gpu_.hooks.overlay = [](VkCommandBuffer commands) {
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), commands);
    };
#ifdef VULKCORE_DESKTOP_EDITOR
    gpu_.legacyTerrain = true;
    gpu_.hooks.preview = &resourcePreview_;
#endif
    gpu_.hooks.beforeResize = [this] {
#ifdef VULKCORE_DESKTOP_EDITOR
        destroyResourcePreviewTargets();
#endif
        invalidateRealtimeEffectPipelines();
    };
    gpu_.hooks.afterResize = [this](std::uint32_t count) {
        configureHdrComposition();
        if (!sceneLoadApplying_) gpu_.updateSceneTextureDescriptors();
        ImGui_ImplVulkan_SetMinImageCount(std::max(2u, count));
    };
    gpu_.initialize(window);
    if (mode_ == Mode::Scene) loadResourceSettings();
    initializeEmptyScene();
    if (mode_ == Mode::Scene) {
        discoverModelResources();
        discoverSceneResources();
    } else {
        ambientLightColor_ = glm::vec3(0.45f, 0.47f, 0.48f);
    }
    createVertexBuffer();
    gpu_.commitMesh(session_.document_.mesh.indices);
    gpu_.createParticleBuffer(static_cast<std::size_t>(ParticleSystem::kMaximumSupportedParticles) *
        ParticleSystem::kVerticesPerParticle * kMaximumParticleSystems + kMoveMarkerVertexCount);
    gpu_.createBoundingBoxBuffers(sizeof(boundingBoxVertices_));
    createMaterialTextures();
    createParticleTextures();
    gpu_.createUniformBuffers();
    bindSceneMaterials();
    gpu_.frames.createCommandBuffers();
    gpu_.frames.createSyncObjects();
    initializeImGui();
    toolUiVisible_ = !hideTools;
    if (mode_ == Mode::ModelViewer) return;
    if (onSceneLoading) onSceneLoading();
    if (!startupScene.empty() && !loadSceneResource(startupScene)) {
        throw std::runtime_error(
            sceneStatus_.empty()
                ? "failed to load startup scene: " + startupScene.string()
                : sceneStatus_
        );
    }
}

Renderer::~Renderer() {
    sceneLoadCancelled_.store(true, std::memory_order_relaxed);
    sceneLoad_.reset();
    if (!gpu_.frames.context_) {
        return;
    }

    // A lost device can be the reason we're unwinding. Never throw from teardown.
    vkDeviceWaitIdle(gpu_.frames.context_->device());
#ifdef VULKCORE_HAS_EFFECT_EDITOR
    effectEditorView_.reset();
#endif
#ifdef VULKCORE_DESKTOP_EDITOR
    destroyResourcePreviewTargets();
    destroyResourcePreviewBuffers();
#endif
    shutdownImGui();
    realtimeEffects_.clear();
}

void Renderer::configureHdrComposition() {
    invalidateRealtimeEffectPipelines();
    gpu_.configureHdrComposition(realtimeHdrSettings(true), hasRealtimePostEffects());
}

} // namespace VulkCore
