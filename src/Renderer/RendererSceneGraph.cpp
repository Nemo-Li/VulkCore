#include "RendererImplementation.hpp"
#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

#include <cctype>

namespace VulkCore {

void Renderer::configurePlayerRunAnimation() {
    auto setup = preparePlayerAnimation(document_.mesh, playerModelAutoScale_);
    simulation_.playerClips = setup.clips;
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
    auto& instances = document_.mesh.skeletalAnimationInstances;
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
    return glm::translate(
               glm::mat4(1.0f),
               playerController_.position()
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

void Renderer::updateSkeletalAnimations(float deltaSeconds) {
    if (currentFrame_ >= vertexBuffers_.size()) return;
    const auto* selection = editor_.sceneEditMode_ ? selectedModelNode() : nullptr;
    const auto* preview = selection ? sceneModelResourceForNode(*selection) : nullptr;
    const auto ranges = simulation_.updateAnimations(document_, deltaSeconds,
        static_cast<std::uint32_t>(vertexBuffers_.size()), playerController_,
        preview ? std::optional{preview->rootNodeId} : std::nullopt);
    for (const auto& [start, count] : ranges) {
        vertexBuffers_[currentFrame_]->upload(
            document_.mesh.vertices.data() + start, sizeof(Vertex) * count, sizeof(Vertex) * start);
    }
}

void Renderer::capturePlayerAfterimage() {
    const ModelNode* player = findSceneNodeById(document_.mesh, kPlayerSceneNodeId);
    if (!player || !simulation_.transforms.contains(kPlayerSceneNodeId)) return;

    auto slot = std::max_element(playerAfterimages_.begin(), playerAfterimages_.end(),
        [](const auto& a, const auto& b) { return a.age < b.age; });
    slot->parts.clear();
    std::uint32_t firstVertex = std::numeric_limits<std::uint32_t>::max();
    std::uint32_t lastVertex = 0;
    const auto collectParts = [&](const auto& self, const ModelNode& node) -> void {
        if (!isSceneNodeRenderEnabled(node.nodeId)) return;
        for (const auto partIndex : node.meshPartIndices) {
            const auto& part = document_.mesh.parts[partIndex];
            if (!part.indexCount) continue;
            const auto begin = document_.mesh.indices.begin() + part.firstIndex;
            const auto [minimum, maximum] = std::minmax_element(begin, begin + part.indexCount);
            firstVertex = std::min(firstVertex, *minimum);
            lastVertex = std::max(lastVertex, *maximum);
            slot->parts.push_back({{part.firstIndex, part.indexCount}, transformForSceneNode(node.nodeId)});
        }
        for (const auto& child : node.children) self(self, child);
    };
    collectParts(collectParts, *player);
    if (slot->parts.empty() || lastVertex >= document_.mesh.vertices.size() ||
        firstVertex > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())) {
        slot->age = kDashAfterimageFade;
        return;
    }

    // Snapshot the CPU-skinned pose while sharing the original immutable index buffer.
    slot->vertices.assign(document_.mesh.vertices.begin() + firstVertex,
        document_.mesh.vertices.begin() + (static_cast<std::size_t>(lastVertex) + 1));
    slot->firstVertex = firstVertex;
    slot->age = 0.0f;
}

void Renderer::updatePlayerAfterimages(float deltaSeconds) {
    for (auto& ghost : playerAfterimages_) {
        ghost.age = std::min(kDashAfterimageFade, ghost.age + deltaSeconds);
    }
    if (playerController_.dashing() && nextPlayerAfterimageSample_ < PlayerController::kDashDurationSeconds &&
        playerController_.dashAnimationTimeSeconds() >= nextPlayerAfterimageSample_) {
        capturePlayerAfterimage();
        do {
            nextPlayerAfterimageSample_ += kDashAfterimageInterval;
        } while (nextPlayerAfterimageSample_ <= playerController_.dashAnimationTimeSeconds());
    }

    VkDeviceSize size = 0;
    for (const auto& ghost : playerAfterimages_) {
        if (ghost.age < kDashAfterimageFade) size += sizeof(Vertex) * ghost.vertices.size();
    }
    if (!size) return;

    // The fence for currentFrame_ has already signaled before scene updates.
    auto& buffer = playerAfterimageBuffers_[currentFrame_];
    if (!buffer || buffer->size() < size) {
        buffer = std::make_unique<Buffer>(*context_, size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    }
    VkDeviceSize offset = 0;
    for (const auto& ghost : playerAfterimages_) {
        if (ghost.age >= kDashAfterimageFade) continue;
        const VkDeviceSize bytes = sizeof(Vertex) * ghost.vertices.size();
        buffer->upload(ghost.vertices.data(), bytes, offset);
        offset += bytes;
    }
}

void Renderer::clearPlayerAfterimages() {
    for (auto& ghost : playerAfterimages_) ghost.age = kDashAfterimageFade;
    nextPlayerAfterimageSample_ = PlayerController::kDashDurationSeconds;
}

void Renderer::updateSceneNodeTransforms(float elapsedSeconds, float deltaSeconds, const glm::vec3& editMovement,
    bool updateSkinning) {
    TransformInput input;
    input.elapsedSeconds = elapsedSeconds;
    input.deltaSeconds = deltaSeconds;
    input.modelScale = modelScale_;
    input.modelCenter = modelCenter_;
    input.playerTransform = playerVisualTransform();
    input.previewNode = kTornadoPreviewNodeId;
    input.previewTransform = tornadoPreviewTransform_;
    input.editing = editor_.sceneEditMode_;
    input.selected = editor_.selectedNode_;
    input.editMovement = editMovement;
    if (terrainScene_) {
        input.groundHeight = [this](glm::vec2 p) { return terrainScene_->renderedHeightAtWorld(p); };
        input.physics = physicsWorld_.get();
    }
    session_.changed(simulation_.updateTransforms(document_, input));
    if (updateSkinning) updateSkeletalAnimations(deltaSeconds);
}

glm::mat4 Renderer::transformForSceneNode(std::uint32_t nodeId) const {
    const auto transformIt = simulation_.transforms.find(nodeId);
    return transformIt != simulation_.transforms.end()
        ? transformIt->second
        : glm::mat4(1.0f);
}

bool Renderer::isSceneNodeRenderEnabled(std::uint32_t nodeId) const {
    if (document_.removed.contains(nodeId)) {
        return false;
    }
    const auto renderStateIt = simulation_.visibility.find(nodeId);
    if (renderStateIt != simulation_.visibility.end()) {
        return renderStateIt->second;
    }

    bool renderEnabled = true;
    if (findInheritedRenderEnabled(document_.mesh.hierarchy, nodeId, true, renderEnabled)) {
        return renderEnabled;
    }
    for (const ModelNode& node : document_.mesh.additionalNodes) {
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
    if (findInheritedMaterialOverride(document_.mesh.hierarchy, nodeId, -1, result)) {
        return result;
    }
    for (const ModelNode& node : document_.mesh.additionalNodes) {
        if (findInheritedMaterialOverride(node, nodeId, -1, result)) {
            return result;
        }
    }
    return -1;
}



} // namespace VulkCore
