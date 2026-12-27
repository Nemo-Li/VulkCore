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

void Renderer::selectModelNode(ModelNode& node) {
    selectedNode_ = document_.reference(node.nodeId);
    selectedResourceType_ = ResourceSelectionType::Model;
    selectedResourceMaterialIndex_ = -1;
    updateBoundingBoxVertices();
}

SkeletalAnimationInstance* Renderer::sceneAnimation(std::uint32_t rootNodeId) {
    auto& instances = document_.mesh.skeletalAnimationInstances;
    const auto match = std::find_if(instances.begin(), instances.end(), [rootNodeId](const auto& instance) {
        return instance.ownerNodeId == rootNodeId && instance.animationCount > 0;
    });
    return match == instances.end() ? nullptr : &*match;
}

void Renderer::drawSkeletalAnimationControls(ModelNode& node, bool& shouldSaveSettings) {
    SkeletalAnimationInstance* instance = nullptr;
    if (mode_ == Mode::ModelViewer) {
        for (auto& candidate : document_.mesh.skeletalAnimationInstances) {
            if (candidate.rootNodeId == node.nodeId) {
                instance = &candidate;
                break;
            }
        }
    } else if (const auto* resource = sceneModelResourceForNode(node)) {
        instance = sceneAnimation(resource->rootNodeId);
    }
    if (!instance || instance->animationCount == 0) return;

    ImGui::SeparatorText("Skeletal Animation");
    if (mode_ == Mode::Scene && !sceneEditMode_) {
        ImGui::TextDisabled("Press F5 to preview a clip.");
        return;
    }
    if (drawAnimationPlayback(document_.mesh, *instance) && mode_ == Mode::Scene) {
        instance->settingsEdited = true;
        shouldSaveSettings = true;
    }
}

bool renderer_detail::drawAnimationPlayback(const MeshData& mesh, SkeletalAnimationInstance& instance) {
    bool changed = ImGui::Checkbox("Animation Enabled", &instance.enabled);
    changed |= ImGui::Checkbox("Loop", &instance.looping);
    changed |= ImGui::DragFloat(
        "Playback Speed",
        &instance.playbackSpeed,
        0.01f,
        -4.0f,
        4.0f,
        "%.2fx"
    );
    if (instance.playbackSpeed == 0.0f) {
        instance.playbackSpeed = 1.0f;
    }

    const std::size_t animationStart = instance.animationStart;
    const std::size_t animationEnd = animationStart + instance.animationCount;
    if (animationStart >= mesh.skeletalAnimations.size() ||
        animationEnd > mesh.skeletalAnimations.size()) {
        ImGui::TextUnformatted("Animation data is incomplete for this instance.");
        return changed;
    }
    instance.activeClip = std::min<std::uint32_t>(
        instance.activeClip,
        instance.animationCount - 1
    );
    const auto& currentName = mesh.skeletalAnimations[animationStart + instance.activeClip].name;
    const char* activeClipName = currentName.empty() ? "Unnamed clip" : currentName.c_str();
    if (ImGui::BeginCombo("Clip", activeClipName)) {
        for (std::uint32_t clipIndex = 0;
             clipIndex < instance.animationCount;
             ++clipIndex) {
            const SkeletalAnimationClip& clip = mesh.skeletalAnimations[
                animationStart + clipIndex
            ];
            const bool selected = clipIndex == instance.activeClip;
            const std::string label = clip.name.empty()
                ? "Animation " + std::to_string(clipIndex)
                : clip.name;
            ImGui::PushID(static_cast<int>(clipIndex));
            if (ImGui::Selectable(label.c_str(), selected)) {
                instance.activeClip = clipIndex;
                instance.timeSeconds = 0.0f;
                instance.enabled = true;
                instance.playing = true;
                changed = true;
            }
            if (selected) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    if (instance.playing) {
        if (ImGui::Button("Pause")) {
            instance.playing = false;
            changed = true;
        }
    } else if (ImGui::Button("Play")) {
        instance.enabled = true;
        instance.playing = true;
        changed = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Restart")) {
        instance.timeSeconds = 0.0f;
        instance.enabled = true;
        instance.playing = true;
        changed = true;
    }

    const auto& activeClip = mesh.skeletalAnimations[animationStart + instance.activeClip];
    const double ticksPerSecond = activeClip.ticksPerSecond > 0.0
        ? activeClip.ticksPerSecond
        : 25.0;
    const float durationSeconds = activeClip.durationTicks > 0.0
        ? static_cast<float>(activeClip.durationTicks / ticksPerSecond)
        : 0.0f;
    if (durationSeconds > 0.0f) {
        instance.timeSeconds = std::clamp(instance.timeSeconds, 0.0f, durationSeconds);
        ImGui::SliderFloat(
            "Time",
            &instance.timeSeconds,
            0.0f,
            durationSeconds,
            "%.3f s"
        );
        ImGui::Text(
            "Clip %.3f s / %zu channels",
            durationSeconds,
            activeClip.channels.size()
        );
    }
    return changed;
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
    const auto* selection = sceneEditMode_ ? selectedModelNode() : nullptr;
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
    input.editing = sceneEditMode_;
    input.selected = selectedNode_;
    input.editMovement = editMovement;
    if (terrainScene_) {
        input.groundHeight = [this](glm::vec2 p) { return terrainScene_->renderedHeightAtWorld(p); };
        input.physics = physicsWorld_.get();
    }
    editorDirty_ |= simulation_.updateTransforms(document_, input);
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



void Renderer::drawMaterialControls(
    MaterialData& material,
    std::int32_t materialKey,
    bool& shouldSaveSettings,
    const std::filesystem::path* modelResourcePath
) {
    const std::string editorContext = modelResourcePath == nullptr
        ? "<scene>"
        : normalizedPath(*modelResourcePath).string();
    if (materialEditorContext_ != editorContext) {
        materialEditorContext_ = editorContext;
        materialNameMaterialIndex_ = -1;
        materialTexturePathMaterialIndex_ = -1;
        materialNormalTexturePathMaterialIndex_ = -1;
        materialSpecularTexturePathMaterialIndex_ = -1;
    }
    const auto markMaterialChanged = [&]() {
        material.userModified = true;
        shouldSaveSettings = true;
        if (modelResourcePath != nullptr) {
            synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
        }
    };
    ImGui::TextWrapped("Editing: %s", material.name.c_str());
    if (materialNameMaterialIndex_ != materialKey) {
        materialNameMaterialIndex_ = materialKey;
        materialNameBuffer_.fill('\0');
        const std::size_t copyCount = std::min(
            material.name.size(),
            materialNameBuffer_.size() - 1
        );
        std::copy_n(material.name.data(), copyCount, materialNameBuffer_.data());
    }
    if (ImGui::InputText("Name", materialNameBuffer_.data(), materialNameBuffer_.size())) {
        material.name = materialNameBuffer_.data();
        markMaterialChanged();
    }
    ImGui::ColorEdit4("Base color", &material.baseColor.x);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        markMaterialChanged();
    }
    ImGui::SliderFloat("Metallic", &material.metallic, 0.0f, 1.0f, "%.2f");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        markMaterialChanged();
    }
    ImGui::SliderFloat("Roughness", &material.roughness, 0.04f, 1.0f, "%.2f");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        markMaterialChanged();
    }
    ImGui::SliderFloat("Opacity", &material.opacity, 0.0f, 1.0f, "%.2f");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        markMaterialChanged();
    }
    ImGui::SeparatorText("Emission");
    ImGui::ColorEdit3("Emission color", &material.emissionColor.x);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        markMaterialChanged();
    }
    ImGui::SliderFloat("Emission strength", &material.emissionStrength, 0.0f, 20.0f, "%.2f");
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        markMaterialChanged();
    }

    const std::array<MaterialData::BlendMode, 4> blendModes = {
        MaterialData::BlendMode::Opaque,
        MaterialData::BlendMode::AlphaBlend,
        MaterialData::BlendMode::Additive,
        MaterialData::BlendMode::Multiply,
    };
    const char* blendPreview = materialBlendModeLabel(material.blendMode);
    if (ImGui::BeginCombo("Blend mode", blendPreview)) {
        for (const MaterialData::BlendMode blendMode : blendModes) {
            const bool selected = material.blendMode == blendMode;
            if (ImGui::Selectable(materialBlendModeLabel(blendMode), selected)) {
                material.blendMode = blendMode;
                markMaterialChanged();
            }
            if (selected) {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::Checkbox("Depth write", &material.depthWrite)) {
        markMaterialChanged();
    }
    if (ImGui::Checkbox("Double-sided", &material.doubleSided)) {
        markMaterialChanged();
    }

    const auto drawTextureCandidates = [&, modelResourcePath](
        const char* label,
        ResourceTextureSlot slot,
        std::array<char, 512>& buffer
    ) {
        if (modelResourcePath == nullptr) {
            return;
        }
        const auto cacheIt = modelResourceCache_.find(
            normalizedPath(*modelResourcePath).string()
        );
        if (cacheIt == modelResourceCache_.end() || cacheIt->second.texturePaths.empty()) {
            return;
        }

        std::filesystem::path currentPath;
        switch (slot) {
        case ResourceTextureSlot::BaseColor:
            currentPath = material.texturePath;
            break;
        case ResourceTextureSlot::Normal:
            currentPath = material.normalTexturePath;
            break;
        case ResourceTextureSlot::Specular:
            currentPath = material.specularTexturePath;
            break;
        }
        const std::string preview = currentPath.empty()
            ? "<Choose a texture>"
            : currentPath.filename().string();
        ImGui::PushID(label);
        if (ImGui::BeginCombo("Texture candidates", preview.c_str())) {
            for (const std::filesystem::path& candidate : cacheIt->second.texturePaths) {
                std::error_code relativeError;
                const std::filesystem::path relativePath = std::filesystem::relative(
                    candidate,
                    modelResourcePath->parent_path() / "tex",
                    relativeError
                );
                const std::string candidateLabel = (!relativeError && !relativePath.empty())
                    ? relativePath.generic_string()
                    : candidate.filename().string();
                const bool selected = pathsEqual(candidate, currentPath);
                if (ImGui::Selectable(candidateLabel.c_str(), selected)) {
                    buffer.fill('\0');
                    const std::string candidateString = candidate.string();
                    const std::size_t copyCount = std::min(
                        candidateString.size(),
                        buffer.size() - 1
                    );
                    std::copy_n(candidateString.data(), copyCount, buffer.data());
                    switch (slot) {
                    case ResourceTextureSlot::BaseColor:
                        material.texturePath = candidate;
                        material.embeddedTexture = EmbeddedTextureData{};
                        break;
                    case ResourceTextureSlot::Normal:
                        material.normalTexturePath = candidate;
                        material.embeddedNormalTexture = EmbeddedTextureData{};
                        break;
                    case ResourceTextureSlot::Specular:
                        material.specularTexturePath = candidate;
                        material.embeddedSpecularTexture = EmbeddedTextureData{};
                        break;
                    }
                    synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
                    rebuildMaterialResources();
                    markMaterialChanged();
                }
                if (selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    };

    if (materialTexturePathMaterialIndex_ != materialKey) {
        materialTexturePathMaterialIndex_ = materialKey;
        materialTexturePathBuffer_.fill('\0');
        const std::string path = material.texturePath.string();
        const std::size_t copyCount = std::min(
            path.size(),
            materialTexturePathBuffer_.size() - 1
        );
        std::copy_n(path.data(), copyCount, materialTexturePathBuffer_.data());
    }
    ImGui::InputText(
        "Base color texture",
        materialTexturePathBuffer_.data(),
        materialTexturePathBuffer_.size()
    );
    drawTextureCandidates(
        "BaseColorCandidates",
        ResourceTextureSlot::BaseColor,
        materialTexturePathBuffer_
    );
    if (ImGui::Button("Load material texture")) {
        material.texturePath = materialTexturePathBuffer_.data();
        material.embeddedTexture = EmbeddedTextureData{};
        if (modelResourcePath != nullptr) {
            synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
        }
        rebuildMaterialResources();
        markMaterialChanged();
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear texture")) {
        material.texturePath.clear();
        material.embeddedTexture = EmbeddedTextureData{};
        materialTexturePathBuffer_.fill('\0');
        if (modelResourcePath != nullptr) {
            synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
        }
        rebuildMaterialResources();
        markMaterialChanged();
    }

    const auto syncTexturePathBuffer = [](
        std::array<char, 512>& buffer,
        std::int32_t& bufferMaterialIndex,
        std::int32_t materialIndex,
        const std::filesystem::path& path
    ) {
        if (bufferMaterialIndex == materialIndex) {
            return;
        }
        bufferMaterialIndex = materialIndex;
        buffer.fill('\0');
        const std::string pathString = path.string();
        const std::size_t copyCount = std::min(pathString.size(), buffer.size() - 1);
        std::copy_n(pathString.data(), copyCount, buffer.data());
    };

    syncTexturePathBuffer(
        materialNormalTexturePathBuffer_,
        materialNormalTexturePathMaterialIndex_,
        materialKey,
        material.normalTexturePath
    );
    ImGui::InputText(
        "Normal texture",
        materialNormalTexturePathBuffer_.data(),
        materialNormalTexturePathBuffer_.size()
    );
    drawTextureCandidates(
        "NormalCandidates",
        ResourceTextureSlot::Normal,
        materialNormalTexturePathBuffer_
    );
    if (ImGui::Button("Load normal texture")) {
        material.normalTexturePath = materialNormalTexturePathBuffer_.data();
        material.embeddedNormalTexture = EmbeddedTextureData{};
        if (modelResourcePath != nullptr) {
            synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
        }
        rebuildMaterialResources();
        markMaterialChanged();
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear normal")) {
        material.normalTexturePath.clear();
        material.embeddedNormalTexture = EmbeddedTextureData{};
        materialNormalTexturePathBuffer_.fill('\0');
        if (modelResourcePath != nullptr) {
            synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
        }
        rebuildMaterialResources();
        markMaterialChanged();
    }

    syncTexturePathBuffer(
        materialSpecularTexturePathBuffer_,
        materialSpecularTexturePathMaterialIndex_,
        materialKey,
        material.specularTexturePath
    );
    ImGui::InputText(
        "Specular texture",
        materialSpecularTexturePathBuffer_.data(),
        materialSpecularTexturePathBuffer_.size()
    );
    drawTextureCandidates(
        "SpecularCandidates",
        ResourceTextureSlot::Specular,
        materialSpecularTexturePathBuffer_
    );
    if (ImGui::Button("Load specular texture")) {
        material.specularTexturePath = materialSpecularTexturePathBuffer_.data();
        material.embeddedSpecularTexture = EmbeddedTextureData{};
        if (modelResourcePath != nullptr) {
            synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
        }
        rebuildMaterialResources();
        markMaterialChanged();
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear specular")) {
        material.specularTexturePath.clear();
        material.embeddedSpecularTexture = EmbeddedTextureData{};
        materialSpecularTexturePathBuffer_.fill('\0');
        if (modelResourcePath != nullptr) {
            synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
        }
        rebuildMaterialResources();
        markMaterialChanged();
    }

    if (modelResourcePath != nullptr) {
        synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
    }
}


} // namespace VulkCore
