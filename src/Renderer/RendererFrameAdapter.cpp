#include "vulkcore/Renderer/Renderer.hpp"
#include "RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <iostream>
#include <glm/gtc/matrix_transform.hpp>
#include "SceneLoadTask.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

namespace VulkCore {
using namespace renderer_detail;

bool Renderer::drawFrame() {
    auto& metrics = gpu_.frames.metrics;
    if (!metrics) return wasPresented(coordinator_.run(*this, *this));
    const auto start = Buffer::uploadedBytes();
    *metrics = {};
    const auto result = coordinator_.run(*this, *this, &*metrics);
    metrics->uploadBytes = Buffer::uploadedBytes() - start;
    return wasPresented(result);
}

void Renderer::beforeFrame() {
    if (frameFailed_) throw std::logic_error("Cannot reuse an abandoned swapchain frame");
#ifdef VULKCORE_DESKTOP_EDITOR
    if (sceneLoad_) advanceSceneLoad();
    else editor_.processCommands();
#endif
    if (auto request = sceneLoad_ ? std::nullopt : session_.takeRequest()) {
        const auto& [action, path] = *request;
        if (action == SceneChange::Close) {
            clearSceneData();
            toolUiVisible_ = true;
            session_.markSaved();
            editor_.sceneEditMode_ = false;
            sceneStatus_.clear();
            sceneStatusFailed_ = false;
        }
#ifdef VULKCORE_DESKTOP_EDITOR
        else if (action == SceneChange::Open) {
            loadingScenePath_ = path;
            sceneLoad_ = std::make_unique<SceneLoadTask>(loadSceneSteps(path, true));
        }
#endif
        else {
            const auto before = session_.document_.path;
            const bool changed = action == SceneChange::Create ? createNewEmptyScene() : loadSceneResource(path);
            if (changed || session_.document_.path != before) session_.markSaved();
        }
    }
}

FrameTiming Renderer::frameTiming() const {
    const auto now = std::chrono::steady_clock::now();
    return FrameTiming::sample(std::chrono::duration<float>(now - startTime_).count(), lastFrameElapsedSeconds_,
        fixedFrameOutput_.empty() ? std::nullopt : std::optional<float>(transitionPlayer_.flowTime));
}

void Renderer::simulateFrame(const FrameTiming& timing, bool viewportHovered, FrameStorage& storage) {
    const float particleDeltaSeconds = timing.delta;
#ifdef VULKCORE_DESKTOP_EDITOR
    if ((playerController_.active() || transitionSettings_.enabled) &&
        (!toolUiVisible() || terrainEditorActive())) {
        restoreSceneCamera();
    }
#endif
    if (captureQ_ && timing.captureTime) {
        updatePlayerController(0, false, true);
        timing.advance([&](float elapsed, float dt) {
            advanceSwordCuts(dt);
            updatePlayerController(dt, false);
            updateSceneNodeTransforms(elapsed, dt, glm::vec3(0));
            updateRealtimeEffects(dt);
        }, [&](float dt) { updateSkeletalAnimations(dt, storage); });
        updateCameraBasis();
        lastFrameElapsedSeconds_ = timing.elapsed;
        return;
    }
    advanceSwordCuts(particleDeltaSeconds);
    updatePlayerController(particleDeltaSeconds, viewportHovered);
    if (playerController_.dashStarted() ||
        (playerController_.airStriking() && playerController_.triggeredSkill() == PlayerSkill::R)) {
        // The previous render still contains the pose at the start of the dash.
        capturePlayerAfterimage();
        nextPlayerAfterimageSample_ = kDashAfterimageInterval;
    }
#ifdef VULKCORE_DESKTOP_EDITOR
    editor_.updateTerrainEditorCamera(particleDeltaSeconds, viewportHovered);
#endif
    updateTransition(timing.transitionDelta);
    updateCameraBasis();
    glm::vec3 editMovement(0.0f);
#ifdef VULKCORE_DESKTOP_EDITOR
    editMovement = editor_.updateGameEditorSelection(particleDeltaSeconds, viewportHovered);
#endif
    timing.advance([&](float elapsed, float dt) {
        updateSceneNodeTransforms(elapsed, dt, editMovement);
    }, [&](float dt) {
        updateSkeletalAnimations(dt, storage);
    });
    updatePlayerAfterimages(particleDeltaSeconds);
#ifdef VULKCORE_DESKTOP_EDITOR
    if (resourcePreview_.draw) {
        for (const auto& [start, count] : updateSkeletalMesh(
            resourcePreview_.mesh, particleDeltaSeconds, kMaxFramesInFlight)) {
            storage.patches.push_back({VertexTarget::Preview, start,
                std::span<const Vertex>(resourcePreview_.mesh.vertices).subspan(start, count)});
        }
    }
#endif
    lastFrameElapsedSeconds_ = timing.elapsed;
    updateRealtimeEffects(particleDeltaSeconds);
    if (mode_ == Mode::ModelViewer) updateBoundingBoxVertices();
}

RenderPacket Renderer::extractFrame(const FrameTiming& timing, bool viewportHovered, FrameStorage& storage) {
    RenderPacket packet;
    const auto clipFromScene = buildCamera(packet.camera);
    packet.clipFromScene = clipFromScene;
#ifdef VULKCORE_DESKTOP_EDITOR
    playerAimClip_ = clipFromScene;
    if (clipFromScene && mode_ == Mode::ModelViewer) editor_.drawViewerPoints(*clipFromScene);
    if (clipFromScene) {
        if (terrainEditorActive()) editor_.updateTerrainEditorTool(*clipFromScene, viewportHovered);
        else {
            editor_.drawGameSelectionOutline(*clipFromScene);
        }
    }
#endif
    updateParticleSystems(timing.delta, cameraRight_, cameraUp_);
    updateMushroomInstances();
    updateRoadIndex();
    updateGrassCoverage();

    packet.tornadoBackground = session_.document_.path.filename() == "tornado.scene";
    packet.transitionEnabled = transitionSettings_.enabled;
    packet.transitionProgress = transitionPlayer_.progress;
    packet.worldEye = cameraPosition_ / modelScale_ + modelCenter_;
    packet.roadIndex = roadIndex_;
    packet.roadRevision = roadIndexRevision_;
    packet.terrainLayers = packet.camera.paintedTerrain()
        ? gpu_.uploads.terrainMeadowRockLayers_ : gpu_.uploads.terrainRoadMaterialLayers_;
    packet.ochreDirtRatio = ochreDirtRatio_;
    packet.grassRevision = grassRevision_;
    packet.grassInstances = grassCoverage_.instances();
    packet.grassRanges = grassCoverage_.ranges();
    packet.grassHeightScale = grassHeightScale_;
    packet.grassGrowth = grassGrowth_;
    packet.grassGroundCoverEnabled = gpu_.uploads.terrainGrass_.groundCover && isSceneNodeRenderEnabled(kGrassSceneNodeId);
    packet.needsOpaqueSnapshot = realtimeNeedsOpaqueSnapshot();
    packet.afterimages = playerAfterimages_;
    packet.particles = particleDrawRanges_;
    packet.particleVertices = particleVertices_;
    if (const auto* selection = mode_ == Mode::ModelViewer ? selectedModelNode() : nullptr;
        selection && selection->hasBounds) packet.boundingBox = boundingBoxVertices_;

    RenderWorldView world;
    world.bindSceneMesh(session_.document_.mesh);
    world.materialSlots = gpu_.uploads.materialTextures_.size();
    world.visible = [this](auto id) { return isSceneNodeRenderEnabled(id); };
    world.transform = [this](auto id) { return transformForSceneNode(id); };
    world.models = forestModels_;
    if (meadowDetailModel_) {
        world.detailParts = forestModels_[*meadowDetailModel_].parts;
        world.detailRanges = meadowDetails_.ranges();
        packet.camera.driftSurface = meadowDetails_.driftSurface();
        packet.detailInstances = meadowDetails_.instances();
        packet.detailRevision = meadowDetailRevision_;
    }
    world.forest = forestInstances_;
    world.placements = placementInstances_;
    world.props = mushroomInstances_;
    extractSwordCuts(world, packet);
    world.roadNode = kTerrainRoadSceneNodeId;
    world.sunNode = kSunSceneNodeId;
    world.shadows = gpu_.targets.sunShadowsActive_;
    world.cullTerrain = terrainFrustumCullingEnabled_;
    world.water = kWaterRenderingEnabled;
    world.grassReady = !packet.grassInstances.empty();
    world.bladeAlbedo = !!gpu_.uploads.terrainGrass_.bladeAlbedo;
    world.details = !!gpu_.uploads.terrainGrass_.details;
    world.forwardY = cameraForward_.y;
#ifdef VULKCORE_DESKTOP_EDITOR
    world.separateRoad = terrainScene_ && terrainScene_->hasRoadMesh();
    if (resourcePreview_.draw) world.preview.emplace(previewView());
#endif
    packet = RenderExtract::extract(world, storage, packet);
#ifdef VULKCORE_DESKTOP_EDITOR
    if (editor_.sceneEditMode_ && !terrainEditorActive() && mode_ == Mode::Scene) {
        const auto* selected = editor_.selection();
        if (selected && sceneModelResourceForNode(*selected)) {
            std::unordered_set<std::uint32_t> ids;
            const auto collect = [&](const auto& self, const ModelNode& node) -> void {
                ids.insert(node.nodeId);
                for (const auto& child : node.children) self(self, child);
            };
            collect(collect, *selected);
            for (auto& item : storage.opaque) item.highlighted = ids.contains(item.nodeId);
            for (auto& item : storage.transparent) item.highlighted = ids.contains(item.nodeId);
        }
    }
#endif
    terrainDrawCandidates_ = packet.terrainCandidates;
    terrainDrawCulled_ = packet.terrainCulled;
    if (!fixedFrameOutput_.empty()) {
        if (!forestInstances_.empty()) {
            std::cerr << "Visible forest instances by LOD: " << packet.forestLodCounts[0] << ", "
                      << packet.forestLodCounts[1] << ", " << packet.forestLodCounts[2] << '\n';
        }
        if (!placementInstances_.empty()) {
            std::cerr << "Visible placed models by LOD: " << packet.placementLodCounts[0] << ", "
                      << packet.placementLodCounts[1] << ", " << packet.placementLodCounts[2] << '\n';
        }
    }
    return packet;
}

void Renderer::logCapture(bool hdr, bool directSdr, bool needsOpaqueSnapshot,
    std::uint32_t postProcessEffect, std::uint32_t materialCount) const {
    std::cout << "Capture path=" << (hdr ? "hdr" : directSdr ? "direct-sdr" : "offscreen-sdr")
              << " snapshot=" << needsOpaqueSnapshot << " post=" << postProcessEffect
              << " nodes=" << session_.simulation_.transforms.size() << " materials=" << materialCount
              << " warnings=" << sceneResourceWarnings_.size() << '\n';
    for (const auto& [id, config] : session_.document_.patrols) {
        const auto state = session_.simulation_.patrolStates.find(id);
        const auto patrol = state == session_.simulation_.patrolStates.end() ? PatrolState{} : state->second;
        const auto transform = transformForSceneNode(id);
        std::cout << "Patrol node=" << id << " distance=" << patrol.distance
                  << " returning=" << patrol.returning << " matrix=";
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row) std::cout << ' ' << transform[column][row];
        std::cout << '\n';
    }
}

} // namespace VulkCore
