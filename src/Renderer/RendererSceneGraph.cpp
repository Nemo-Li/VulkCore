#include "vulkcore/Renderer/Renderer.hpp"
#include "RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <utility>
#include <glm/gtc/matrix_transform.hpp>
#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

#include <cctype>

namespace VulkCore {
using namespace renderer_detail;

void Renderer::configurePlayerRunAnimation() {
    auto setup = preparePlayerAnimation(session_.document_.mesh, playerModelAutoScale_);
    session_.simulation_.playerClips = setup.clips;
    playerController_.configureBasicAttack(setup.clips.basicAttackDuration);
    playerController_.setAerialUltimate(setup.clips.aerialUltimate);
    for (std::size_t i = 0; i < setup.skillDurations.size(); ++i) {
        if (setup.skillDurations[i]) {
            playerController_.configureSkillAnimation(static_cast<PlayerSkill>(i), *setup.skillDurations[i]);
        }
    }
    if (setup.clips.run) {
        playerController_.configureRunGait(setup.cycleDurationSeconds, setup.groundSpeed,
            std::move(setup.footTractionSamples));
    }
}

SkeletalAnimationInstance* Renderer::sceneAnimation(std::uint32_t rootNodeId) {
    auto& instances = session_.document_.mesh.skeletalAnimationInstances;
    const auto match = std::find_if(instances.begin(), instances.end(), [rootNodeId](const auto& instance) {
        return instance.ownerNodeId == rootNodeId && instance.animationCount > 0;
    });
    return match == instances.end() ? nullptr : &*match;
}

glm::mat4 Renderer::particleObjectTransform(const ModelNode& node) const {
    const glm::mat4 rotation =
        glm::rotate(
            glm::mat4(1.0f),
            glm::radians(node.transformRotationDegrees.z),
            glm::vec3(0.0f, 0.0f, 1.0f)
        ) *
        glm::rotate(
            glm::mat4(1.0f),
            glm::radians(node.transformRotationDegrees.y),
            glm::vec3(0.0f, 1.0f, 0.0f)
        ) *
        glm::rotate(
            glm::mat4(1.0f),
            glm::radians(node.transformRotationDegrees.x),
            glm::vec3(1.0f, 0.0f, 0.0f)
        );
    return glm::translate(glm::mat4(1.0f), node.transformTranslation) *
        rotation *
        glm::scale(
            glm::mat4(1.0f),
            glm::vec3(std::max(node.transformScaleFactor, kMinimumModelScaleFactor))
        );
}

glm::mat4 Renderer::playerVisualTransform() const {
    if (!playerController_.active()) {
        return glm::mat4(1.0f);
    }
    const float safeAutoScale = std::max(
        playerModelAutoScale_,
        std::numeric_limits<float>::epsilon()
    );
    // Spell4 already raises both root bones. Remove that travel from the mesh
    // because the dynamic player capsule now performs the ascent and descent.
    const float phase = playerController_.airStrikePhase();
    const float rootLift = 2.6f * glm::smoothstep(0.11f, 0.18f, phase) *
        (1.0f - glm::smoothstep(0.72f, 0.785f, phase));
    return glm::translate(
               glm::mat4(1.0f),
               playerController_.position() - glm::vec3(0, rootLift * safeAutoScale, 0)
           ) *
        glm::rotate(
            glm::mat4(1.0f),
            playerController_.facingYawRadians(),
            glm::vec3(0.0f, 1.0f, 0.0f)
        ) *
        glm::scale(glm::mat4(1.0f), glm::vec3(safeAutoScale)) *
        glm::translate(
            glm::mat4(1.0f),
            glm::vec3(0.0f, playerModelGroundOffset_, 0.0f)
        );
}

void Renderer::updateSkeletalAnimations(float deltaSeconds, FrameStorage& storage) {
    if (gpu_.frames.currentFrame_ >= gpu_.uploads.vertexBuffers_.size()) return;
    const auto* selection = editor_.sceneEditMode_ ? selectedModelNode() : nullptr;
    const auto* preview = selection ? sceneModelResourceForNode(*selection) : nullptr;
    // Editing and model inspection read deformed CPU vertices for picking and bounds.
    const auto skin = [&](const SkeletalAnimationInstance& instance, std::span<const SkinMatrix> palette) {
        if (editor_.sceneEditMode_ || !gpu_.canSkin(instance)) return false;
        storage.skinning.push_back({instance.vertexStart, static_cast<std::uint32_t>(storage.skinMatrices.size())});
        storage.skinMatrices.insert(storage.skinMatrices.end(), palette.begin(), palette.end());
        return true;
    };
    const auto ranges = session_.simulation_.updateAnimations(session_.document_, deltaSeconds,
        static_cast<std::uint32_t>(gpu_.uploads.vertexBuffers_.size()), playerController_,
        preview ? std::optional{preview->rootNodeId} : std::nullopt, skin);
    for (const auto& [start, count] : ranges) {
        storage.patches.push_back({VertexTarget::Scene, start,
            std::span<const Vertex>(session_.document_.mesh.vertices).subspan(start, count)});
    }
}

void Renderer::capturePlayerAfterimage() {
    const ModelNode* player = findSceneNodeById(session_.document_.mesh, kPlayerSceneNodeId);
    if (!player || !session_.simulation_.transforms.contains(kPlayerSceneNodeId)) return;

    auto slot = std::max_element(playerAfterimages_.begin(), playerAfterimages_.end(),
        [](const auto& a, const auto& b) { return a.age < b.age; });
    slot->parts.clear();
    std::uint32_t firstVertex = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t lastVertex = 0;
    const auto collectParts = [&](const auto& self, const ModelNode& node) -> void {
        if (!isSceneNodeRenderEnabled(node.nodeId)) return;
        for (const auto partIndex : node.meshPartIndices) {
            const auto& part = session_.document_.mesh.parts[partIndex];
            if (!part.indexCount) continue;
            const auto begin = session_.document_.mesh.indices.begin() + part.firstIndex;
            const auto [minimum, maximum] = std::minmax_element(begin, begin + part.indexCount);
            firstVertex = std::min(firstVertex, *minimum);
            lastVertex = std::max(lastVertex, *maximum);
            slot->parts.push_back({{part.firstIndex, part.indexCount}, transformForSceneNode(node.nodeId)});
        }
        for (const auto& child : node.children) self(self, child);
    };
    collectParts(collectParts, *player);
    if (slot->parts.empty() || lastVertex >= session_.document_.mesh.vertices.size() ||
        firstVertex > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())) {
        slot->age = kDashAfterimageFade;
        return;
    }

    // The last evaluated sockets describe the exact pose at either sampling point.
    auto& mesh = session_.document_.mesh;
    for (const auto& instance : mesh.skeletalAnimationInstances) {
        if (instance.ownerNodeId == kPlayerSceneNodeId && gpu_.canSkin(instance))
            materializePose(mesh, instance);
    }
    slot->vertices.assign(session_.document_.mesh.vertices.begin() + firstVertex,
        session_.document_.mesh.vertices.begin() + (static_cast<std::size_t>(lastVertex) + 1));
    slot->firstVertex = firstVertex;
    slot->age = 0.0f;
}

void Renderer::updatePlayerAfterimages(float deltaSeconds) {
    for (auto& ghost : playerAfterimages_) {
        ghost.age = std::min(kDashAfterimageFade, ghost.age + deltaSeconds);
    }
    const float time = playerController_.airStriking() ? playerController_.attackAnimationTimeSeconds()
        : playerController_.dashAnimationTimeSeconds();
    if ((playerController_.dashing() || playerController_.airStriking()) && nextPlayerAfterimageSample_ < PlayerController::kDashDurationSeconds &&
        time >= nextPlayerAfterimageSample_) {
        capturePlayerAfterimage();
        do {
            nextPlayerAfterimageSample_ += kDashAfterimageInterval;
        } while (nextPlayerAfterimageSample_ <= time);
    }

}

void Renderer::clearPlayerAfterimages() {
    for (auto& ghost : playerAfterimages_) ghost.age = kDashAfterimageFade;
    nextPlayerAfterimageSample_ = PlayerController::kDashDurationSeconds;
}

void Renderer::updateSceneNodeTransforms(float elapsedSeconds, float deltaSeconds, const glm::vec3& editMovement) {
    TransformInput input;
    input.elapsedSeconds = elapsedSeconds;
    input.deltaSeconds = deltaSeconds;
    input.modelScale = modelScale_;
    input.modelCenter = modelCenter_;
    input.playerTransform = playerVisualTransform();
    if (playerController_.active()) {
        input.playerPosition = playerController_.position();
        input.playerSpawn = playerController_.spawnPosition();
    }
    input.previewNode = kTornadoPreviewNodeId;
    input.previewTransform = tornadoPreviewTransform_;
    input.editing = editor_.sceneEditMode_;
    if (!sword_.hiddenNodes.empty()) {
        input.cutAway = [this](auto id) { return sword_.hiddenNodes.contains(id); };
    }
    input.selected = editor_.selectedNode_;
    input.editMovement = editMovement;
    if (terrainScene_) {
        input.groundHeight = [this](glm::vec2 p) { return terrainScene_->renderedHeightAtWorld(p); };
    }
    if (terrainScene_ || input.editing || !session_.document_.staticColliders.empty() || !session_.simulation_.colliderResets.empty())
        input.physics = physicsWorld_.get();
    session_.changed(session_.simulation_.updateTransforms(session_.document_, input));
}

glm::mat4 Renderer::transformForSceneNode(std::uint32_t nodeId) const {
    const auto transformIt = session_.simulation_.transforms.find(nodeId);
    return transformIt != session_.simulation_.transforms.end()
        ? transformIt->second
        : glm::mat4(1.0f);
}

bool Renderer::isSceneNodeRenderEnabled(std::uint32_t nodeId) const {
    if (session_.document_.removed.contains(nodeId)) {
        return false;
    }
    const auto renderStateIt = session_.simulation_.visibility.find(nodeId);
    if (renderStateIt != session_.simulation_.visibility.end()) {
        return renderStateIt->second;
    }

    bool renderEnabled = true;
    if (findInheritedRenderEnabled(session_.document_.mesh.hierarchy, nodeId, true, renderEnabled)) {
        return renderEnabled;
    }
    for (const ModelNode& node : session_.document_.mesh.additionalNodes) {
        if (findInheritedRenderEnabled(node, nodeId, true, renderEnabled)) {
            return renderEnabled;
        }
    }
    return true;
}

void Renderer::updateBoundingBoxVertices() {
    boundingBoxVertices_.fill(Vertex{});
    const auto* selected = selectedModelNode();
    if (!selected || !selected->hasBounds) {
        return;
    }

    const glm::mat4 nodeTransform = transformForSceneNode(selected->nodeId);

    const glm::vec3& minimum = selected->boundsMinimum;
    const glm::vec3& maximum = selected->boundsMaximum;
    const std::array<glm::vec3, 8> corners = {
        glm::vec3(minimum.x, minimum.y, minimum.z),
        glm::vec3(maximum.x, minimum.y, minimum.z),
        glm::vec3(maximum.x, maximum.y, minimum.z),
        glm::vec3(minimum.x, maximum.y, minimum.z),
        glm::vec3(minimum.x, minimum.y, maximum.z),
        glm::vec3(maximum.x, minimum.y, maximum.z),
        glm::vec3(maximum.x, maximum.y, maximum.z),
        glm::vec3(minimum.x, maximum.y, maximum.z)
    };

    for (std::size_t vertexIndex = 0; vertexIndex < kBoundingBoxEdges.size(); ++vertexIndex) {
        boundingBoxVertices_[vertexIndex].position = glm::vec3(
            nodeTransform * glm::vec4(corners[kBoundingBoxEdges[vertexIndex]], 1.0f)
        );
    }
}

std::int32_t Renderer::inheritedMaterialOverrideForSceneNode(std::uint32_t nodeId) const {
    std::int32_t result = -1;
    if (findInheritedMaterialOverride(session_.document_.mesh.hierarchy, nodeId, -1, result)) {
        return result;
    }
    for (const ModelNode& node : session_.document_.mesh.additionalNodes) {
        if (findInheritedMaterialOverride(node, nodeId, -1, result)) {
            return result;
        }
    }
    return -1;
}



} // namespace VulkCore
