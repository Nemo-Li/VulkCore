#include "vulkcore/Renderer/Renderer.hpp"
#include "../Renderer/RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <imgui.h>
#include "vulkcore/Terrain/Terrain.hpp"
#include "vulkcore/Physics/PhysicsWorld.hpp"

namespace VulkCore {
using namespace renderer_detail;

void DesktopEditor::drawParticleSystemControls(std::uint32_t nodeId, bool& shouldSaveSettings, ModelNode* node) {
    const auto systemIt = backend_.particleSystems_.find(nodeId);
    if (systemIt == backend_.particleSystems_.end()) {
        ImGui::TextWrapped("Particle component is not available for this object.");
        return;
    }
    ParticleSystem& particleSystem = systemIt->second;
    ParticleSystemSettings& settings = particleSystem.settings();
    bool settingsChanged = false;
    if (backend_.particleTexturePathNodeId_ != nodeId) {
        backend_.particleTexturePathNodeId_ = nodeId;
        backend_.particleTexturePathBuffer_.fill('\0');
        const std::string path = settings.texturePath.string();
        const std::size_t copyCount = std::min(
            path.size(),
            backend_.particleTexturePathBuffer_.size() - 1
        );
        std::copy_n(path.data(), copyCount, backend_.particleTexturePathBuffer_.data());
    }

    if (node) {
        ImGui::SeparatorText("GameObject Transform");
        ImGui::DragFloat3(
            "Object position",
            &node->transformTranslation.x,
            0.01f,
            -2.0f,
            2.0f,
            "%.2f"
        );
        shouldSaveSettings |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::DragFloat3(
            "Object rotation",
            &node->transformRotationDegrees.x,
            1.0f,
            -360.0f,
            360.0f,
            "%.1f deg"
        );
        shouldSaveSettings |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SliderFloat(
            "Object scale",
            &node->transformScaleFactor,
            kMinimumModelScaleFactor,
            kMaximumModelScaleFactor,
            "%.2fx"
        );
        shouldSaveSettings |= ImGui::IsItemDeactivatedAfterEdit();
    }

    bool enabled = settings.enabled;
    if (ImGui::Checkbox("Enabled", &enabled)) {
        particleSystem.setEnabled(enabled);
        shouldSaveSettings = true;
    }
    ImGui::SameLine();
    ImGui::Text("Alive: %zu", particleSystem.aliveCount());
    if (node && ImGui::Checkbox("Play on awake", &settings.playOnAwake)) {
        shouldSaveSettings = true;
    }
    bool looping = settings.looping;
    if (ImGui::Checkbox("Looping", &looping)) {
        settings.looping = looping;
        settingsChanged = true;
    }
    if (ImGui::Button("Play")) {
        particleSystem.play();
    }
    ImGui::SameLine();
    if (ImGui::Button("Stop")) {
        particleSystem.stop();
    }
    ImGui::SameLine();
    if (ImGui::Button("Restart")) {
        particleSystem.restart();
    }

    int maxParticles = static_cast<int>(settings.maxParticles);
    if (ImGui::SliderInt("Max particles", &maxParticles, 1, static_cast<int>(
            ParticleSystem::kMaximumSupportedParticles))) {
        settings.maxParticles = static_cast<std::uint32_t>(maxParticles);
        settingsChanged = true;
    }
    ImGui::SliderFloat("Duration", &settings.duration, 0.05f, 60.0f, "%.2f s");
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SliderFloat("Emission rate", &settings.emissionRate, 0.0f, 1000.0f, "%.1f /s");
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();

    ImGui::SeparatorText("Main Module");
    ImGui::SliderFloat("Start lifetime", &settings.startLifetime, 0.02f, 20.0f, "%.2f s");
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SliderFloat("Lifetime randomness", &settings.lifetimeRandomness, 0.0f, 1.0f, "%.2f");
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SliderFloat("Start speed", &settings.startSpeed, 0.0f, 8.0f, "%.2f");
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SliderFloat("Speed randomness", &settings.speedRandomness, 0.0f, 1.0f, "%.2f");
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SliderFloat("Gravity", &settings.gravityModifier, -4.0f, 4.0f, "%.2f");
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();
    if (node) {
        ImGui::DragFloat3(
            "Position",
            &settings.position.x,
            0.01f,
            -2.0f,
            2.0f,
            "%.2f"
        );
        settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();
    }

    ImGui::SeparatorText("Shape");
    const char* shapeLabels[] = {"Point", "Sphere", "Cone", "Tornado", "Ring"};
    int shape = static_cast<int>(settings.shape);
    if (ImGui::Combo("Emitter shape", &shape, shapeLabels, IM_ARRAYSIZE(shapeLabels))) {
        settings.shape = static_cast<ParticleSystemSettings::Shape>(shape);
        settingsChanged = true;
    }
    ImGui::SliderFloat("Spread", &settings.spreadDegrees, 0.0f, 89.0f, "%.1f deg");
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::DragFloat3(
        "Direction",
        &settings.emissionDirection.x,
        0.01f,
        -1.0f,
        1.0f,
        "%.2f"
    );
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SliderFloat("Shape radius", &settings.shapeRadius, 0.0f, 1.0f, "%.2f");
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();

    ImGui::SeparatorText("Over Lifetime");
    ImGui::SliderFloat("Start size", &settings.startSize, 0.001f, 0.5f, "%.3f");
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SliderFloat("End size", &settings.endSize, 0.001f, 0.5f, "%.3f");
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SliderFloat(
        "Rotation speed",
        &settings.rotationSpeedDegrees,
        -360.0f,
        360.0f,
        "%.1f deg/s"
    );
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::ColorEdit4("Start color", &settings.startColor.x);
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::ColorEdit4("End color", &settings.endColor.x);
    settingsChanged |= ImGui::IsItemDeactivatedAfterEdit();

    const char* blendLabels[] = {"Alpha", "Additive"};
    int blendMode = static_cast<int>(settings.blendMode);
    if (ImGui::Combo("Blend mode", &blendMode, blendLabels, IM_ARRAYSIZE(blendLabels))) {
        settings.blendMode = static_cast<ParticleSystemSettings::BlendMode>(blendMode);
        settingsChanged = true;
    }

    ImGui::SeparatorText("Renderer");
    ImGui::InputText(
        "Particle texture",
        backend_.particleTexturePathBuffer_.data(),
        backend_.particleTexturePathBuffer_.size()
    );
    if (ImGui::Button("Load particle texture")) {
        settings.texturePath = backend_.particleTexturePathBuffer_.data();
        backend_.loadParticleTexture(nodeId);
        shouldSaveSettings = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear particle texture")) {
        settings.texturePath.clear();
        backend_.particleTexturePathBuffer_.fill('\0');
        backend_.loadParticleTexture(nodeId);
        shouldSaveSettings = true;
    }
    if (backend_.gpu_.uploads.particleTextures_.contains(nodeId)) {
        ImGui::TextWrapped("Texture loaded; RGBA is multiplied by particle color.");
    } else {
        ImGui::TextWrapped("No valid texture; using the soft-circle fallback.");
    }
    if (node && ImGui::Button("Reset particle settings")) {
        particleSystem.setSettings(ParticleSystemSettings{});
        backend_.particleTexturePathBuffer_.fill('\0');
        backend_.loadParticleTexture(nodeId);
        shouldSaveSettings = true;
    }
    if (settingsChanged) {
        particleSystem.setSettings(ParticleSystem::sanitizeSettings(settings));
        shouldSaveSettings = true;
    }
}

void DesktopEditor::drawSkeletalAnimationControls(const ModelNode& node, bool& shouldSaveSettings) {
    const auto* resource = backend_.mode_ == Renderer::Mode::Scene ? backend_.sceneModelResourceForNode(node) : nullptr;
    if (backend_.mode_ == Renderer::Mode::Scene && !resource) return;
    const auto id = resource ? resource->rootNodeId : node.nodeId;
    const bool viewer = backend_.mode_ == Renderer::Mode::ModelViewer;
    if (!session_.animation(id, viewer)) return;
    ImGui::SeparatorText("Skeletal Animation");
    if (backend_.mode_ == Renderer::Mode::Scene && !sceneEditMode_) {
        ImGui::TextDisabled("Press F5 to preview a clip.");
        return;
    }
    if (session_.editAnimation(id, viewer, [&](SkeletalAnimationInstance& instance) {
        return drawAnimationPlayback(session_.document().mesh, instance);
    }) && !viewer) shouldSaveSettings = true;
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

void DesktopEditor::drawMaterialControls(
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
            backend_.synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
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
        Renderer::ResourceTextureSlot slot,
        std::array<char, 512>& buffer
    ) {
        if (modelResourcePath == nullptr) {
            return;
        }
        const auto cacheIt = backend_.modelResourceCache_.find(
            normalizedPath(*modelResourcePath).string()
        );
        if (cacheIt == backend_.modelResourceCache_.end() || cacheIt->second.texturePaths.empty()) {
            return;
        }

        std::filesystem::path currentPath;
        switch (slot) {
        case Renderer::ResourceTextureSlot::BaseColor:
            currentPath = material.texturePath;
            break;
        case Renderer::ResourceTextureSlot::Normal:
            currentPath = material.normalTexturePath;
            break;
        case Renderer::ResourceTextureSlot::Specular:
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
                    case Renderer::ResourceTextureSlot::BaseColor:
                        material.texturePath = candidate;
                        material.embeddedTexture = EmbeddedTextureData{};
                        break;
                    case Renderer::ResourceTextureSlot::Normal:
                        material.normalTexturePath = candidate;
                        material.embeddedNormalTexture = EmbeddedTextureData{};
                        break;
                    case Renderer::ResourceTextureSlot::Specular:
                        material.specularTexturePath = candidate;
                        material.embeddedSpecularTexture = EmbeddedTextureData{};
                        break;
                    }
                    backend_.synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
                    backend_.rebuildMaterialResources();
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
        Renderer::ResourceTextureSlot::BaseColor,
        materialTexturePathBuffer_
    );
    if (ImGui::Button("Load material texture")) {
        material.texturePath = materialTexturePathBuffer_.data();
        material.embeddedTexture = EmbeddedTextureData{};
        if (modelResourcePath != nullptr) {
            backend_.synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
        }
        backend_.rebuildMaterialResources();
        markMaterialChanged();
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear texture")) {
        material.texturePath.clear();
        material.embeddedTexture = EmbeddedTextureData{};
        materialTexturePathBuffer_.fill('\0');
        if (modelResourcePath != nullptr) {
            backend_.synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
        }
        backend_.rebuildMaterialResources();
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
        Renderer::ResourceTextureSlot::Normal,
        materialNormalTexturePathBuffer_
    );
    if (ImGui::Button("Load normal texture")) {
        material.normalTexturePath = materialNormalTexturePathBuffer_.data();
        material.embeddedNormalTexture = EmbeddedTextureData{};
        if (modelResourcePath != nullptr) {
            backend_.synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
        }
        backend_.rebuildMaterialResources();
        markMaterialChanged();
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear normal")) {
        material.normalTexturePath.clear();
        material.embeddedNormalTexture = EmbeddedTextureData{};
        materialNormalTexturePathBuffer_.fill('\0');
        if (modelResourcePath != nullptr) {
            backend_.synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
        }
        backend_.rebuildMaterialResources();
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
        Renderer::ResourceTextureSlot::Specular,
        materialSpecularTexturePathBuffer_
    );
    if (ImGui::Button("Load specular texture")) {
        material.specularTexturePath = materialSpecularTexturePathBuffer_.data();
        material.embeddedSpecularTexture = EmbeddedTextureData{};
        if (modelResourcePath != nullptr) {
            backend_.synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
        }
        backend_.rebuildMaterialResources();
        markMaterialChanged();
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear specular")) {
        material.specularTexturePath.clear();
        material.embeddedSpecularTexture = EmbeddedTextureData{};
        materialSpecularTexturePathBuffer_.fill('\0');
        if (modelResourcePath != nullptr) {
            backend_.synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
        }
        backend_.rebuildMaterialResources();
        markMaterialChanged();
    }

    if (modelResourcePath != nullptr) {
        backend_.synchronizeModelResourceMaterial(*modelResourcePath, materialKey, material);
    }
}




} // namespace VulkCore
