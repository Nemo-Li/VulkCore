#include "vulkcore/Scene/SceneSerializer.hpp"
#include "vulkcore/Renderer/Renderer.hpp"
#include "RendererPrivate.hpp"
#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <imgui.h>
#include <fstream>
#include <utility>
#include <glm/gtc/matrix_transform.hpp>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include "HdrComposition.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

#include <bit>
#include <cstring>
#include <span>
#include <glm/gtx/euler_angles.hpp>
#include <glm/gtx/norm.hpp>
#include <glm/gtx/quaternion.hpp>
#include "Vulkan/RealtimeEffect.hpp"

namespace VulkCore {
using namespace renderer_detail;
using namespace effect_detail;
namespace {

void updateRibbon(Layer& layer, float time, float width, float radius,
                  const glm::mat4& model, glm::vec3 camera) {
    if (std::abs(glm::determinant(model)) < std::numeric_limits<float>::min()) return;
    const glm::vec3 localCamera = glm::inverse(model) * glm::vec4(camera, 1.0f);
    const auto point = [&](unsigned i) -> glm::vec3 {
        constexpr float pi = glm::pi<float>();
        const auto u = float(i) / float(layer.segments);
        const auto f = time * layer.speed * 0.35f - (1 - u) * layer.tail;
        const auto angle = f * 2 * pi * layer.turns;
        if (layer.path == 3) {
            const float frameNumber = std::floor(time * 18);
            const float taper = layer.jitter * std::sin(u * pi);
            return {std::sin(i * 7.7f + frameNumber + layer.salt) * taper, u * layer.ribbonHeight,
                std::cos(i * 11.3f + frameNumber) * taper};
        }
        if (layer.path == 2) {
            const float t = glm::clamp(f, 0.0f, 1.0f);
            const float s = std::sin(t * pi);
            return {(t - 0.5f) * radius * 2, s * layer.ribbonHeight, s * radius * 0.35f};
        }
        const float height = layer.path == 1 ? std::sin(angle * 0.7f) * layer.ribbonHeight * 0.4f : f * layer.ribbonHeight;
        return {std::cos(angle) * radius, height, std::sin(angle) * radius};
    };
    auto previous = point(0);
    auto current = previous;
    for (unsigned i = 0; i <= layer.segments; ++i) {
        const auto next = i < layer.segments ? point(i + 1) : current;
        glm::vec3 side = glm::cross(next - previous, localCamera - current);
        const float length = glm::length(side);
        side = length > 0.000001f ? side * (width * 0.5f / length) : glm::vec3(0.0f);
        layer.ribbonVertices[i * 2].position = current - side;
        layer.ribbonVertices[i * 2 + 1].position = current + side;
        previous = current;
        current = next;
    }
}

} // namespace

bool Renderer::hasRealtimePostEffects() const {
    return std::any_of(realtimeEffects_.begin(), realtimeEffects_.end(), [](const auto& pair) { return pair.second->hasPost(); });
}

HdrSettings Renderer::realtimeHdrSettings(bool includeInactive) const {
    if (hdrSettings_.enabled) return hdrSettings_;
    HdrSettings settings;
    settings.clearColor = {0.015f, 0.02f, 0.03f};
    settings.bloomIntensity = 0.0f;
    settings.bloomRadius = 0.0f;
    settings.bloomThreshold = std::numeric_limits<float>::max();
    for (const auto& [id, effect] : realtimeEffects_) {
        if (!effect->bloom || (!includeInactive && (!effect->playing || !isSceneNodeRenderEnabled(id)))) continue;
        settings.enabled = true;
        settings.bloomLevels = 5;
        settings.bloomIntensity = std::max(settings.bloomIntensity, effect->bloomStrength);
        settings.bloomThreshold = std::min(settings.bloomThreshold, effect->bloomThreshold);
        settings.bloomRadius = std::max(settings.bloomRadius, effect->bloomRadius);
    }
    return settings;
}

void Renderer::addRealtimeEffect(std::uint32_t id, const std::filesystem::path& path) {
    require(realtimeEffects_.size() < kMaximumEffects, "The scene reached its realtime effect instance limit.");
    require(!findSceneNodeById(session_.document_.mesh, id) && !realtimeEffects_.contains(id), "Duplicate effect node ID.");
    auto effect = std::make_shared<RealtimeEffect>(*gpu_.frames.context_, path);
    effect->load();
    ModelNode node;
    node.name = effect->name.empty() ? pathUtf8(path.stem()) : effect->name;
    node.nodeId = id;
    node.objectType = SceneObjectType::RealtimeEffect;
    realtimeEffects_.emplace(id, effect);
    try {
        // Pipeline creation validates the imported shaders against the live render passes.
        if constexpr (kHdrCompositionEnabled) {
            const bool addPost = effect->hasPost() && (!gpu_.targets.hdrComposition_ || !gpu_.targets.hdrComposition_->effectPostPass());
            const bool addBloom = realtimeHdrSettings(true).bloomLevels && (!gpu_.targets.hdrComposition_ || !gpu_.targets.hdrComposition_->hasBloom());
            if (addPost || addBloom) {
                gpu_.frames.context_->waitIdle();
                configureHdrComposition();
            }
            require(!effect->hasPost() || (gpu_.targets.hdrComposition_ && gpu_.targets.hdrComposition_->effectPostPass()),
                "Effect post-processing requires an HDR-capable Vulkan device.");
        }
        effect->preparePipelines(gpu_.targets.hdrComposition_ ? gpu_.targets.hdrComposition_->geometryPass() : gpu_.targets.renderPass_,
            gpu_.targets.hdrComposition_ ? gpu_.targets.hdrComposition_->effectPostPass() : VK_NULL_HANDLE);
        session_.document_.mesh.additionalNodes.push_back(std::move(node));
    } catch (...) {
        realtimeEffects_.erase(id);
        if (gpu_.targets.hdrComposition_ &&
            ((gpu_.targets.hdrComposition_->effectPostPass() && !hasRealtimePostEffects()) ||
             (gpu_.targets.hdrComposition_->hasBloom() && !realtimeHdrSettings(true).bloomLevels))) {
            configureHdrComposition();
        }
        throw;
    }
}

glm::vec3 Renderer::realtimeEffectSceneUp() const {
    return terrainScene_ ? glm::vec3(0.0f, 1.0f, 0.0f) :
        (authoredView_.enabled ? authoredView_.up : kDefaultSceneUp);
}

void Renderer::restoreSceneCamera() {
    if (!previousSceneCamera_) return;
    cameraPosition_ = previousSceneCamera_->position;
    cameraTarget_ = previousSceneCamera_->target;
    effectCamera_ = previousSceneCamera_->framing;
    previousSceneCamera_.reset();
    cameraBasisInitialized_ = false;
    cameraOrbitDragging_ = false;
}

#ifdef VULKCORE_DESKTOP_EDITOR
void Renderer::frameRealtimeEffect(const ModelNode& node) {
    const auto& effect = *realtimeEffects_.at(node.nodeId);
    if (!previousSceneCamera_) {
        previousSceneCamera_ = SceneCamera{cameraPosition_, cameraTarget_, effectCamera_};
        if (editor_.terrainEditorCamera_ && !playerController_.active()) {
            previousSceneCamera_->position = editor_.terrainEditorCamera_->originalPosition;
            previousSceneCamera_->target = editor_.terrainEditorCamera_->originalTarget;
        }
    }
    editor_.terrainEditorCamera_.reset();
    editor_.sceneEditTool_ = DesktopEditor::SceneEditTool::SelectTransform;

    const auto basis = glm::rotation(glm::vec3(0, 1, 0), realtimeEffectSceneUp());
    const auto rotation = glm::quat(glm::radians(node.transformRotationDegrees)) * basis;
    const float size = node.transformScaleFactor;
    const auto origin = effect.position.value_or(node.transformTranslation);
    const auto toScene = [&](glm::vec3 point) {
        return (origin - modelCenter_ + rotation * (point * size)) * modelScale_;
    };
    cameraTarget_ = toScene(effect.previewTarget);
    cameraPosition_ = cameraTarget_ + rotation * (effect.previewPosition - effect.previewTarget) * (size * modelScale_);
    effectCamera_ = EffectCamera{rotation * glm::vec3(0.0f, 1.0f, 0.0f), effect.previewFov, effect.previewAspect};
    cameraBasisInitialized_ = false;
    cameraOrbitDragging_ = false;
}

void Renderer::importRealtimeEffect(const std::filesystem::path& path) {
    try {
        std::uint32_t id = kParticleSceneNodeBase;
        while (findSceneNodeById(session_.document_.mesh, id) || session_.document_.removed.contains(id) || particleSystems_.contains(id)) {
            require(++id < kLegacyPlayerEffectNodeBase, "No free effect node ID.");
        }
        addRealtimeEffect(id, normalizedPath(path));
        editor_.selectedNode_ = session_.document_.reference(id);
        const auto basis = glm::rotation(glm::vec3(0, 1, 0), realtimeEffectSceneUp());
        // Match the preview's point of interest to the current scene aim.
        selectedModelNode()->transformTranslation = cameraTarget_ / modelScale_ + modelCenter_ -
            basis * realtimeEffects_.at(id)->previewTarget;
        frameRealtimeEffect(*selectedModelNode());
        editor_.editorSelection_ = EditorSelection::Node;
        editor_.editorPart_.reset();
        session_.changed();
        sceneStatusFailed_ = false;
        sceneStatus_ = "Imported realtime effect. Save the scene to retain it.";
    } catch (const std::exception& error) {
        sceneStatusFailed_ = true;
        sceneStatus_ = error.what();
    }
}
#endif

bool Renderer::playRealtimeEffect(std::uint32_t id, std::optional<glm::vec3> worldPosition) {
    const auto found = realtimeEffects_.find(id);
    if (found == realtimeEffects_.end()) return false;
    auto& effect = *found->second;
    effect.position = worldPosition;
    effect.travel.reset();
    effect.time = 0.0f;
    effect.playing = true;
    return true;
}

bool Renderer::stopRealtimeEffect(std::uint32_t id) {
    const auto found = realtimeEffects_.find(id);
    if (found == realtimeEffects_.end()) return false;
    found->second->playing = false;
    return true;
}

#ifdef VULKCORE_DESKTOP_EDITOR
bool Renderer::drawRealtimeEffectControls(ModelNode& node) {
    const auto it = realtimeEffects_.find(node.nodeId);
    if (it == realtimeEffects_.end()) return false;
    auto& effect = *it->second;
    ImGui::SeparatorText("Realtime Effect");
    ImGui::TextDisabled("%zu layers / %.2f s", effect.layers.size(), effect.duration);
    ImGui::TextWrapped("%s", pathUtf8(effect.path).c_str());
    bool edited = ImGui::DragFloat3("Position", &node.transformTranslation.x, 0.05f);
    edited |= ImGui::DragFloat3("Rotation", &node.transformRotationDegrees.x, 1.0f);
    edited |= ImGui::DragFloat("Scale", &node.transformScaleFactor, 0.025f, kMinimumModelScaleFactor, kMaximumRealtimeEffectScale,
        "%.2f", ImGuiSliderFlags_AlwaysClamp);
    const auto skill = std::find_if(playerSkillEffects_.begin(), playerSkillEffects_.end(),
        [&node](const auto& binding) { return binding && binding->nodeId == node.nodeId; });
    if (skill == playerSkillEffects_.end()) {
        edited |= ImGui::Checkbox("Play on awake", &effect.autoPlay);
        edited |= ImGui::Checkbox("Loop", &effect.loop);
    } else {
        ImGui::TextDisabled("Player skill %c", kPlayerSkillKeys[skill - playerSkillEffects_.begin()]);
    }
    if (ImGui::Button("Replay")) playRealtimeEffect(node.nodeId);
    ImGui::SameLine();
    if (ImGui::Button("Stop")) stopRealtimeEffect(node.nodeId);
#ifdef VULKCORE_DESKTOP_EDITOR
    if (ImGui::Button("Frame Effect")) {
        frameRealtimeEffect(node);
        edited |= !playerController_.active() && !transitionSettings_.enabled;
    }
    if (previousSceneCamera_) {
        ImGui::SameLine();
        if (ImGui::Button("Return to Scene Camera")) {
            restoreSceneCamera();
            edited |= !playerController_.active() && !transitionSettings_.enabled;
        }
    }
#endif
    return edited;
}
#endif

void Renderer::collectRealtimeEffects(SceneSettings& settings, const std::filesystem::path& target) const {
    for (const auto& node : session_.document_.mesh.additionalNodes) {
        const auto it = realtimeEffects_.find(node.nodeId);
        if (it == realtimeEffects_.end()) continue;
        const auto& effect = *it->second;
        auto& record = settings.pendingRealtimeEffects.emplace_back();
        record.id = node.nodeId;
        record.path = sceneReference(target, effect.path);
        record.autoPlay = effect.autoPlay;
        record.loop = effect.loop;
        for (std::size_t index = 0; index < playerSkillEffects_.size(); ++index) {
            const auto& skill = playerSkillEffects_[index];
            if (skill && skill->nodeId == node.nodeId) {
                record.skillIndex = index;
                record.skill = *skill;
                break;
            }
        }
    }
}

void Renderer::loadRealtimeEffect(std::uint32_t id, const std::filesystem::path& path, bool autoPlay, bool loop) {
    addRealtimeEffect(id, path);
    auto& effect = *realtimeEffects_.at(id);
    effect.autoPlay = effect.playing = autoPlay;
    effect.loop = loop;
}

void Renderer::invalidateRealtimeEffectPipelines() {
    for (auto& [id, effect] : realtimeEffects_) effect->destroyPipelines();
}

void Renderer::updatePlayerSkillEffects() {
    const float yaw = playerController_.facingYawRadians();
    const glm::vec3 forward(std::sin(yaw), 0.0f, std::cos(yaw));
    const auto triggered = static_cast<std::size_t>(playerController_.triggeredSkill());
    for (std::size_t index = 0; index < playerSkillEffects_.size(); ++index) {
        const auto& skill = playerSkillEffects_[index];
        if (!skill || (index != triggered && !skill->followPlayer)) continue;
        const glm::vec3 position = playerController_.position() + forward * skill->forwardOffset +
            glm::vec3(0.0f, skill->heightOffset, 0.0f);
        if (index == triggered) {
            if (playRealtimeEffect(skill->nodeId, position) && skill->travelSpeed > 0.0f) {
                const auto ground = terrainScene_
                    ? terrainScene_->renderedHeightAtWorld({position.x, position.z}) : std::nullopt;
                auto& effect = *realtimeEffects_.at(skill->nodeId);
                effect.travel = RealtimeEffect::Travel{
                    position, forward * skill->travelSpeed, yaw, skill->travelDelay, ground};
                effect.travel->sword = index == static_cast<std::size_t>(PlayerSkill::Q) &&
                    effect.path.filename() == "sword-wave.vfx3d";
            }
        } else if (const auto it = realtimeEffects_.find(skill->nodeId); it != realtimeEffects_.end()) {
            auto& effect = *it->second;
            // Replay in the editor uses the authored position rather than attaching to the player.
            if (effect.playing && effect.position) effect.position = position;
        }
    }
}

void Renderer::updateRealtimeEffects(float dt) {
    for (auto& [id, effect] : realtimeEffects_) {
        if (!effect->playing) continue;
        const float previousTime = effect->time;
        effect->time += dt;
        if (auto& travel = effect->travel; travel && effect->time > travel->delay) {
            auto position = travel->origin + travel->velocity *
                (std::min(effect->time, effect->duration) - travel->delay);
            if (terrainScene_ && travel->startGround) {
                if (const auto ground = terrainScene_->renderedHeightAtWorld({position.x, position.z})) {
                    position.y += *ground - *travel->startGround;
                }
            }
            const auto& q = playerSkillEffects_[static_cast<std::size_t>(PlayerSkill::Q)];
            if (q && q->nodeId == id && physicsWorld_ && playerController_.active() && !editor_.sceneEditMode_) {
                const SwordSweep blade{effect->position.value_or(travel->origin), position,
                    glm::normalize(travel->velocity)};
                if (travel->sword && previousTime <= travel->delay) {
                    sword_.releaseAge = effect->time - travel->delay;
                    sword_.origin = travel->origin;
                    sword_.forward = blade.forward;
                }
                bool hit = travel->sword && sweepSword(blade);
                constexpr float launchSpeed = 9.0f;
                for (const auto& [enemy, patrol] : session_.document_.patrols) {
                    if (travel->hitEnemies.contains(enemy)) continue;
                    PhysicsWorld::CapsuleMotion sweep{blade.from, blade.to, 3.f, 1.f};
                    if (travel->sword) {
                        const auto target = physicsWorld_->characterTarget(enemy);
                        if (!target) continue;
                        const float x = glm::dot(target->foot - blade.from, blade.across());
                        const auto shift = blade.offset(x) - glm::vec3(0, .31f, 0);
                        sweep = {blade.from + shift, blade.to + shift, .62f, .29f};
                    }
                    if (physicsWorld_->tryKnockUp(enemy, sweep, launchSpeed)) {
                        hit = true;
                        travel->hitEnemies.insert(enemy);
                    }
                }
                if (hit && !travel->impacted) {
                    travel->impacted = true;
                    if (travel->sword) sword_.contactAge = 0;
#ifndef VULKCORE_OHOS
                    if (playerAudio_) playerAudio_->hitQ();
#endif
                }
            }
            effect->position = position;
        }
        if (effect->time >= effect->duration) {
            if (!effect->loop) {
                effect->playing = false;
                continue;
            }
            effect->time = std::fmod(effect->time, effect->duration);
        }
    }
}

void Renderer::prepareRealtimeEffects(UniformBufferObject& scene) {
    if (realtimeEffects_.empty()) return;
    const auto basis = glm::mat4_cast(glm::rotation(glm::vec3(0, 1, 0), realtimeEffectSceneUp()));
    for (const auto& node : session_.document_.mesh.additionalNodes) {
        const auto it = realtimeEffects_.find(node.nodeId);
        if (it == realtimeEffects_.end()) continue;
        const auto& effect = it->second;
        gpu_.options.effects.push_back(effect.get());
        const auto rotation = glm::mat4_cast(glm::quat(glm::radians(node.transformRotationDegrees)));
        const auto heading = effect->travel ? glm::rotate(glm::mat4(1.0f), effect->travel->yaw, glm::vec3(0, 1, 0))
                                           : glm::mat4(1.0f);
        const auto object = scene.model * glm::translate(glm::mat4(1.0f),
            effect->position.value_or(node.transformTranslation)) * heading * rotation * basis *
            glm::scale(glm::mat4(1), glm::vec3(node.transformScaleFactor));
        const bool visible = effect->playing && isSceneNodeRenderEnabled(node.nodeId);
        for (auto& layer : effect->layers) {
            const float time = effect->time - layer.start;
            auto& frame = layer.frames[gpu_.frames.currentFrame_];
            frame.active = visible && time >= 0 && time <= layer.duration;
            if (!frame.active) continue;
            auto at = [&](Track index) { return layer.tracks[index].at(time); };
            if (layer.kind == Post && (!kHdrCompositionEnabled || at(PostStrength) <= 0.00001f)) {
                frame.active = false;
                continue;
            }
            const auto matrix = object * glm::translate(glm::mat4(1), glm::vec3(at(Px), at(Py), at(Pz))) *
                glm::eulerAngleXYZ(at(Rx), at(Ry), at(Rz)) * glm::scale(glm::mat4(1), glm::vec3(at(Sx), at(Sy), at(Sz)));
            const float scale = std::sqrt((glm::length2(glm::vec3(matrix[0])) + glm::length2(glm::vec3(matrix[1])) +
                glm::length2(glm::vec3(matrix[2]))) / 3.0f);
            if (layer.kind == Light) {
                auto& count = scene.effectLightCount.x;
                if (count < float(scene.effectLightPosition.size()) && at(LightIntensity) > 0.0f) {
                    const auto index = std::size_t(count++);
                    scene.effectLightPosition[index] = {glm::vec3(matrix[3]), layer.lightDistance * scale};
                    scene.effectLightColor[index] = {layer.tint * at(LightIntensity), layer.lightDecay};
                }
                continue;
            }
            auto& uniform = layer.uniforms;
            uniform.model = matrix;
            if (layer.kind == Mesh) {
                const auto r = at(Radius);
                const auto size = layer.shape == 1
                    ? glm::vec3(at(Width), layer.horizontal ? 1.0f : at(Height), layer.horizontal ? at(Height) : 1.0f)
                    : glm::vec3(r, layer.shape == 4 || layer.shape == 5 ? at(Height) : r, r);
                uniform.model = glm::scale(matrix, size);
            }
            const glm::vec3 viewCenter = scene.view * matrix[3];
            const auto projection = scene.projection;
            const float nearPlane = projection[3][2] / projection[2][2];
            const float farPlane = projection[2][3] == 0.0f ? (projection[3][2] - 1.0f) / projection[2][2]
                : projection[3][2] / (projection[2][2] + 1.0f);
            const std::array values{time, effect->time, time / layer.duration, effect->seed,
                at(Intensity), at(Opacity), layer.style, float(layer.kind == Ribbon),
                layer.softness, float(layer.textures[0] != 0), float(bool(layer.flags & OpaqueInput)), scale,
                layer.tint.r, layer.tint.g, layer.tint.b, 0.0f,
                layer.secondary.r, layer.secondary.g, layer.secondary.b, 0.0f,
                at(Speed), at(Gravity), at(Drag), at(Turbulence),
                at(Size), at(Stretch), at(RotationSpeed), layer.continuous,
                layer.cycle, layer.emissionWindow, at(PostStrength), 0.0f,
                nearPlane, farPlane, 0.0f, 0.0f,
                viewCenter.x, viewCenter.y, viewCenter.z, scale * at(PostRadius)};
            static_assert(values.size() == kCustomStart);
            std::copy(values.begin(), values.end(), uniform.values.begin());
            for (auto slot : layer.animatedCustom) uniform.values[slot] = layer.tracks[kTrackCount + slot].at(time);
            if (layer.kind == Ribbon) updateRibbon(layer, time, at(RibbonWidth), at(RibbonRadius), matrix, cameraPosition_);
        }
    }
}

bool Renderer::realtimeNeedsOpaqueSnapshot() const {
    for (const auto& [id, effect] : realtimeEffects_) {
        // Custom materials can access opaque color/depth even at softness zero.
        for (const auto& layer : effect->layers) {
            if (layer.kind != Light && (layer.flags & OpaqueInput) && layer.frames[gpu_.frames.currentFrame_].active) return true;
        }
    }
    return false;
}

bool Renderer::hasActiveRealtimePost(bool afterBloom) const {
    for (const auto& [id, effect] : realtimeEffects_) {
        for (const auto& layer : effect->layers) {
            if (layer.kind == Post && layer.frames[gpu_.frames.currentFrame_].active &&
                bool(layer.flags & AfterBloom) == afterBloom) return true;
        }
    }
    return false;
}

} // namespace VulkCore
