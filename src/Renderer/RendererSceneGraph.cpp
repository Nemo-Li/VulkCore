#include "RendererImplementation.hpp"
#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

#include <cctype>

namespace VulkCore {

namespace {

double animationTicksForTime(
    double timeTicks,
    const std::vector<AnimationVectorKey>& keys,
    AnimationBehavior behavior
) {
    if (keys.size() < 2 || (timeTicks >= keys.front().timeTicks &&
        timeTicks <= keys.back().timeTicks)) {
        return timeTicks;
    }
    const double first = keys.front().timeTicks;
    const double last = keys.back().timeTicks;
    const double span = last - first;
    if (behavior == AnimationBehavior::Repeat && span > std::numeric_limits<double>::epsilon()) {
        double wrapped = std::fmod(timeTicks - first, span);
        if (wrapped < 0.0) {
            wrapped += span;
        }
        return first + wrapped;
    }
    return std::clamp(timeTicks, first, last);
}

glm::vec3 sampleVectorKeys(
    const std::vector<AnimationVectorKey>& keys,
    double timeTicks,
    AnimationBehavior preBehavior,
    AnimationBehavior postBehavior,
    const glm::vec3& fallback
) {
    if (keys.empty()) {
        return fallback;
    }
    const AnimationBehavior behavior = timeTicks < keys.front().timeTicks
        ? preBehavior
        : postBehavior;
    const double sampleTime = animationTicksForTime(timeTicks, keys, behavior);
    if (sampleTime <= keys.front().timeTicks) {
        return keys.front().value;
    }
    if (sampleTime >= keys.back().timeTicks) {
        return keys.back().value;
    }
    const auto upperIt = std::upper_bound(
        keys.begin(),
        keys.end(),
        sampleTime,
        [](double value, const AnimationVectorKey& key) {
            return value < key.timeTicks;
        }
    );
    const std::size_t upperIndex = static_cast<std::size_t>(upperIt - keys.begin());
    if (upperIndex == 0 || upperIndex >= keys.size()) {
        return keys.back().value;
    }
    const AnimationVectorKey& left = keys[upperIndex - 1];
    const AnimationVectorKey& right = keys[upperIndex];
    const double span = right.timeTicks - left.timeTicks;
    const float factor = span <= std::numeric_limits<double>::epsilon()
        ? 0.0f
        : static_cast<float>((sampleTime - left.timeTicks) / span);
    return glm::mix(left.value, right.value, factor);
}

double animationTicksForTime(
    double timeTicks,
    const std::vector<AnimationRotationKey>& keys,
    AnimationBehavior behavior
) {
    if (keys.size() < 2 || (timeTicks >= keys.front().timeTicks &&
        timeTicks <= keys.back().timeTicks)) {
        return timeTicks;
    }
    const double first = keys.front().timeTicks;
    const double last = keys.back().timeTicks;
    const double span = last - first;
    if (behavior == AnimationBehavior::Repeat && span > std::numeric_limits<double>::epsilon()) {
        double wrapped = std::fmod(timeTicks - first, span);
        if (wrapped < 0.0) {
            wrapped += span;
        }
        return first + wrapped;
    }
    return std::clamp(timeTicks, first, last);
}

glm::quat sampleRotationKeys(
    const std::vector<AnimationRotationKey>& keys,
    double timeTicks,
    AnimationBehavior preBehavior,
    AnimationBehavior postBehavior,
    const glm::quat& fallback
) {
    if (keys.empty()) {
        return fallback;
    }
    const AnimationBehavior behavior = timeTicks < keys.front().timeTicks
        ? preBehavior
        : postBehavior;
    const double sampleTime = animationTicksForTime(timeTicks, keys, behavior);
    if (sampleTime <= keys.front().timeTicks) {
        return glm::normalize(glm::quat(
            keys.front().value.w,
            keys.front().value.x,
            keys.front().value.y,
            keys.front().value.z
        ));
    }
    if (sampleTime >= keys.back().timeTicks) {
        return glm::normalize(glm::quat(
            keys.back().value.w,
            keys.back().value.x,
            keys.back().value.y,
            keys.back().value.z
        ));
    }
    const auto upperIt = std::upper_bound(
        keys.begin(),
        keys.end(),
        sampleTime,
        [](double value, const AnimationRotationKey& key) {
            return value < key.timeTicks;
        }
    );
    const std::size_t upperIndex = static_cast<std::size_t>(upperIt - keys.begin());
    if (upperIndex == 0 || upperIndex >= keys.size()) {
        return fallback;
    }
    const AnimationRotationKey& left = keys[upperIndex - 1];
    const AnimationRotationKey& right = keys[upperIndex];
    const double span = right.timeTicks - left.timeTicks;
    const float factor = span <= std::numeric_limits<double>::epsilon()
        ? 0.0f
        : static_cast<float>((sampleTime - left.timeTicks) / span);
    const glm::quat leftRotation = glm::normalize(glm::quat(
        left.value.w, left.value.x, left.value.y, left.value.z
    ));
    glm::quat rightRotation = glm::normalize(glm::quat(
        right.value.w, right.value.x, right.value.y, right.value.z
    ));
    // Assimp/FBX may encode the same orientation as q and -q. Keep every
    // interpolation on the short arc explicitly instead of relying on the
    // math library to repair the sign at this call site.
    if (glm::dot(leftRotation, rightRotation) < 0.0f) {
        rightRotation = -rightRotation;
    }
    return glm::normalize(glm::slerp(leftRotation, rightRotation, factor));
}

glm::mat4 animatedLocalTransform(
    const ModelNode& node,
    const SkeletalAnimationChannel* channel,
    double timeTicks
) {
    if (channel == nullptr) {
        return node.localTransform;
    }

    glm::vec3 baseScale(1.0f);
    glm::vec3 baseTranslation(0.0f);
    glm::vec3 skew(0.0f);
    glm::vec4 perspective(0.0f);
    glm::quat baseRotation(1.0f, 0.0f, 0.0f, 0.0f);
    glm::decompose(
        node.localTransform,
        baseScale,
        baseRotation,
        baseTranslation,
        skew,
        perspective
    );

    const glm::vec3 translation = sampleVectorKeys(
        channel->positionKeys,
        timeTicks,
        channel->preBehavior,
        channel->postBehavior,
        baseTranslation
    );
    const glm::vec3 scale = sampleVectorKeys(
        channel->scalingKeys,
        timeTicks,
        channel->preBehavior,
        channel->postBehavior,
        baseScale
    );
    const glm::quat rotation = sampleRotationKeys(
        channel->rotationKeys,
        timeTicks,
        channel->preBehavior,
        channel->postBehavior,
        baseRotation
    );
    return glm::translate(glm::mat4(1.0f), translation) *
        glm::mat4_cast(rotation) *
        glm::scale(glm::mat4(1.0f), scale);
}

std::string normalizedAnimationName(const std::string& name) {
    std::string normalized;
    normalized.reserve(name.size());
    for (const unsigned char character : name) {
        if (std::isalnum(character)) {
            normalized.push_back(static_cast<char>(std::tolower(character)));
        }
    }
    return normalized;
}

int playerRunClipScore(const SkeletalAnimationClip& clip) {
    const std::string name = normalizedAnimationName(clip.name);
    if (name == "yasuorun1anm") {
        return 1000;
    }
    if (name.find("run1") != std::string::npos) {
        return 800;
    }
    if (name == "run" || name == "runanm") {
        return 600;
    }
    if (name.find("run") != std::string::npos) {
        return 400;
    }
    return -1;
}

int playerSkillClipScore(const SkeletalAnimationClip& clip, PlayerSkill skill) {
    const std::string name = normalizedAnimationName(clip.name);
    switch (skill) {
    case PlayerSkill::Q:
        if (name == "spell1wind") return 1100;
        if (name == "attack2") return 1000;
        if (name == "attack3") return 800;
        break;
    case PlayerSkill::W:
        if (name == "yasuospell2anm") return 1000;
        if (name == "attack3") return 900;
        break;
    case PlayerSkill::E:
        if (name == "attack4") return 1000;
        if (name == "attack3") return 900;
        break;
    case PlayerSkill::R:
        if (name == "attackfirst") return 1000;
        if (name == "attack1") return 900;
        break;
    case PlayerSkill::None:
        return -1;
    }
    return name.find("attack") != std::string::npos ? 100 : -1;
}

int footBoneScore(const std::string& sourceName, bool leftFoot) {
    const std::string name = normalizedAnimationName(sourceName);
    const std::string side = leftFoot ? "l" : "r";
    const std::string longSide = leftFoot ? "left" : "right";
    if (name == side + "foot" || name == longSide + "foot") {
        return 1000;
    }
    if (name.find(longSide + "foot") != std::string::npos) {
        return 900;
    }
    if (name.starts_with(side) && name.find("foot") != std::string::npos) {
        return name.find("buff") == std::string::npos ? 800 : 300;
    }
    if (name.ends_with("foot" + side)) {
        return 700;
    }
    return -1;
}

float smoothFootContact(float height, float minimum, float maximum) {
    const float heightRange = maximum - minimum;
    if (heightRange <= std::numeric_limits<float>::epsilon()) {
        return 1.0f;
    }
    const float normalizedHeight = (height - minimum) / heightRange;
    const float transition = std::clamp(
        (normalizedHeight - 0.05f) / 0.3f,
        0.0f,
        1.0f
    );
    const float smoothTransition = transition * transition *
        (3.0f - 2.0f * transition);
    return 1.0f - smoothTransition;
}

struct EstimatedPlayerRunGait {
    float cycleDurationSeconds = 0.0f;
    float groundSpeed = 0.0f;
    std::vector<float> footTractionSamples;
};

EstimatedPlayerRunGait estimatePlayerRunGait(
    const MeshData& mesh,
    const ModelNode& root,
    const SkeletalAnimationInstance& instance,
    const SkeletalAnimationClip& clip,
    float modelAutoScale
) {
    EstimatedPlayerRunGait gait;
    const double ticksPerSecond = clip.ticksPerSecond > 0.0
        ? clip.ticksPerSecond
        : 25.0;
    gait.cycleDurationSeconds = clip.durationTicks > 0.0
        ? static_cast<float>(clip.durationTicks / ticksPerSecond)
        : 0.0f;
    if (!std::isfinite(gait.cycleDurationSeconds) ||
        gait.cycleDurationSeconds <= 0.0f) {
        return gait;
    }

    std::array<std::uint32_t, 2> footNodeIds{
        std::numeric_limits<std::uint32_t>::max(),
        std::numeric_limits<std::uint32_t>::max()
    };
    std::array<int, 2> footScores{-1, -1};
    const std::size_t boneStart = instance.boneStart;
    const std::size_t boneEnd = std::min<std::size_t>(
        mesh.skeletonBones.size(),
        boneStart + instance.boneCount
    );
    for (std::size_t boneIndex = boneStart; boneIndex < boneEnd; ++boneIndex) {
        const SkeletonBone& bone = mesh.skeletonBones[boneIndex];
        if (bone.nodeId == std::numeric_limits<std::uint32_t>::max()) {
            continue;
        }
        for (std::size_t sideIndex = 0; sideIndex < footNodeIds.size(); ++sideIndex) {
            const int score = footBoneScore(bone.name, sideIndex == 0);
            if (score > footScores[sideIndex]) {
                footScores[sideIndex] = score;
                footNodeIds[sideIndex] = bone.nodeId;
            }
        }
    }

    constexpr std::size_t kGaitSampleCount = 90;
    std::array<std::vector<glm::vec3>, 2> footTracks;
    for (std::vector<glm::vec3>& track : footTracks) {
        track.reserve(kGaitSampleCount);
    }
    std::unordered_map<std::uint32_t, const SkeletalAnimationChannel*> channels;
    channels.reserve(clip.channels.size());
    for (const SkeletalAnimationChannel& channel : clip.channels) {
        if (channel.nodeId != std::numeric_limits<std::uint32_t>::max()) {
            channels[channel.nodeId] = &channel;
        }
    }
    for (std::size_t sampleIndex = 0;
         sampleIndex < kGaitSampleCount;
         ++sampleIndex) {
        const double timeTicks = clip.durationTicks *
            static_cast<double>(sampleIndex) /
            static_cast<double>(kGaitSampleCount);
        std::unordered_map<std::uint32_t, glm::mat4> animatedGlobals;
        animatedGlobals.reserve(channels.size());
        const auto evaluateNode = [&channels, timeTicks, &animatedGlobals](
                                      const auto& self,
                                      const ModelNode& node,
                                      const glm::mat4& parentTransform
                                  ) -> void {
            const auto channelIt = channels.find(node.nodeId);
            const SkeletalAnimationChannel* channel = channelIt == channels.end()
                ? nullptr
                : channelIt->second;
            const glm::mat4 globalTransform = parentTransform * animatedLocalTransform(
                node,
                channel,
                timeTicks
            );
            animatedGlobals[node.nodeId] = globalTransform;
            for (const ModelNode& child : node.children) {
                self(self, child, globalTransform);
            }
        };
        evaluateNode(evaluateNode, root, glm::mat4(1.0f));
        for (std::size_t sideIndex = 0; sideIndex < footNodeIds.size(); ++sideIndex) {
            const auto footIt = animatedGlobals.find(footNodeIds[sideIndex]);
            if (footIt != animatedGlobals.end()) {
                footTracks[sideIndex].push_back(glm::vec3(
                    footIt->second[3]
                ));
            }
        }
    }

    std::vector<float> stanceSpeeds;
    std::array<float, 2> minimumFootHeights{0.0f, 0.0f};
    std::array<float, 2> maximumFootHeights{0.0f, 0.0f};
    for (std::size_t sideIndex = 0; sideIndex < footTracks.size(); ++sideIndex) {
        const std::vector<glm::vec3>& track = footTracks[sideIndex];
        if (track.size() != kGaitSampleCount) {
            continue;
        }
        const auto [minimumIt, maximumIt] = std::minmax_element(
            track.begin(),
            track.end(),
            [](const glm::vec3& left, const glm::vec3& right) {
                return left.y < right.y;
            }
        );
        minimumFootHeights[sideIndex] = minimumIt->y;
        maximumFootHeights[sideIndex] = maximumIt->y;
        const float contactHeight = glm::mix(
            minimumIt->y,
            maximumIt->y,
            0.2f
        );
        const float sampleDuration = gait.cycleDurationSeconds /
            static_cast<float>(track.size());
        for (std::size_t sampleIndex = 0; sampleIndex < track.size(); ++sampleIndex) {
            if (track[sampleIndex].y > contactHeight) {
                continue;
            }
            const std::size_t previousIndex =
                (sampleIndex + track.size() - 1) % track.size();
            const std::size_t nextIndex = (sampleIndex + 1) % track.size();
            // Player models use local +Z as forward. A planted foot moves
            // backward relative to an in-place body, revealing ground speed.
            const float groundSpeed = -(
                track[nextIndex].z - track[previousIndex].z
            ) * modelAutoScale / (2.0f * sampleDuration);
            if (std::isfinite(groundSpeed) && groundSpeed > 0.0f) {
                stanceSpeeds.push_back(groundSpeed);
            }
        }
    }

    if (!stanceSpeeds.empty()) {
        std::sort(stanceSpeeds.begin(), stanceSpeeds.end());
        const std::size_t middle = stanceSpeeds.size() / 2;
        gait.groundSpeed = stanceSpeeds.size() % 2 == 0
            ? 0.5f * (stanceSpeeds[middle - 1] + stanceSpeeds[middle])
            : stanceSpeeds[middle];
    }
    const float playerHeight = PlayerController::kBotwLinkHeight;
    if (!std::isfinite(gait.groundSpeed) || gait.groundSpeed <= 0.0f) {
        constexpr float kFallbackStrideHeightRatio = 1.3f;
        gait.groundSpeed = playerHeight * kFallbackStrideHeightRatio /
            gait.cycleDurationSeconds;
    }
    gait.groundSpeed = std::clamp(
        gait.groundSpeed,
        playerHeight * 0.5f,
        playerHeight * 4.0f
    );

    const bool hasLeftTrack = footTracks[0].size() == kGaitSampleCount;
    const bool hasRightTrack = footTracks[1].size() == kGaitSampleCount;
    if (hasLeftTrack || hasRightTrack) {
        gait.footTractionSamples.reserve(kGaitSampleCount);
        for (std::size_t sampleIndex = 0;
             sampleIndex < kGaitSampleCount;
             ++sampleIndex) {
            float traction = 0.0f;
            for (std::size_t sideIndex = 0; sideIndex < footTracks.size(); ++sideIndex) {
                if (footTracks[sideIndex].size() != kGaitSampleCount) {
                    continue;
                }
                traction = std::max(
                    traction,
                    smoothFootContact(
                        footTracks[sideIndex][sampleIndex].y,
                        minimumFootHeights[sideIndex],
                        maximumFootHeights[sideIndex]
                    )
                );
            }
            gait.footTractionSamples.push_back(std::clamp(traction, 0.2f, 1.0f));
        }
    } else {
        gait.footTractionSamples.assign(1, 1.0f);
    }
    return gait;
}

} // namespace

void Renderer::configurePlayerRunAnimation() {
    playerRunAnimationClipIndex_.reset();
    playerDashAnimationClipIndex_.reset();
    playerDashClipDuration_ = 0.0f;
    playerSkillAnimationClips_.fill(std::nullopt);
    SkeletalAnimationInstance* playerInstance = nullptr;
    for (SkeletalAnimationInstance& instance : document_.mesh.skeletalAnimationInstances) {
        if (instance.ownerNodeId == kPlayerSceneNodeId) {
            playerInstance = &instance;
            break;
        }
    }
    if (playerInstance == nullptr) {
        return;
    }

    // A Player never starts an imported animation automatically. Keyboard
    // movement below is the sole owner of its Run clip playback state.
    playerInstance->enabled = false;
    playerInstance->playing = false;
    playerInstance->looping = true;
    playerInstance->timeSeconds = 0.0f;
    playerInstance->bindPoseApplied = true;
    playerInstance->bindPoseUploadFramesRemaining = 0;

    const std::size_t animationStart = playerInstance->animationStart;
    const std::size_t animationEnd = animationStart + playerInstance->animationCount;
    if (playerInstance->animationCount == 0 ||
        animationStart >= document_.mesh.skeletalAnimations.size() ||
        animationEnd > document_.mesh.skeletalAnimations.size()) {
        return;
    }
    int bestScore = -1;
    int bestDashScore = 0;
    std::uint32_t bestClipIndex = 0;
    std::array<int, kPlayerSkillCount> bestSkillScores;
    bestSkillScores.fill(-1);
    for (std::uint32_t clipIndex = 0; clipIndex < playerInstance->animationCount; ++clipIndex) {
        const auto& clip = document_.mesh.skeletalAnimations[animationStart + clipIndex];
        const std::string normalized = normalizedAnimationName(clip.name);
        const int dashScore = normalized == "spell3" || normalized == "spell3model" ? 2
            : (normalized == "dash" || normalized == "dashfront" ? 1 : 0);
        if (dashScore > bestDashScore) {
            bestDashScore = dashScore;
            playerDashAnimationClipIndex_ = clipIndex;
            const double ticksPerSecond = clip.ticksPerSecond > 0.0 ? clip.ticksPerSecond : 25.0;
            playerDashClipDuration_ = static_cast<float>(clip.durationTicks / ticksPerSecond);
        }
        const int runScore = playerRunClipScore(clip);
        if (runScore > bestScore) {
            bestScore = runScore;
            bestClipIndex = clipIndex;
        }
        for (std::size_t index = 0; index < bestSkillScores.size(); ++index) {
            const int skillScore = playerSkillClipScore(clip, static_cast<PlayerSkill>(index));
            if (skillScore > bestSkillScores[index]) {
                bestSkillScores[index] = skillScore;
                playerSkillAnimationClips_[index] = clipIndex;
            }
        }
    }
    for (std::size_t index = 0; index < playerSkillAnimationClips_.size(); ++index) {
        if (!playerSkillAnimationClips_[index]) continue;
        const auto& clip = document_.mesh.skeletalAnimations[animationStart + *playerSkillAnimationClips_[index]];
        const double ticksPerSecond = clip.ticksPerSecond > 0.0 ? clip.ticksPerSecond : 25.0;
        playerController_.configureSkillAnimation(static_cast<PlayerSkill>(index),
            static_cast<float>(clip.durationTicks / ticksPerSecond));
    }
    if (bestScore < 0) return;

    const ModelNode* root = nullptr;
    for (ModelNode& node : document_.mesh.additionalNodes) {
        root = findModelNodeById(node, playerInstance->rootNodeId);
        if (root != nullptr) {
            break;
        }
    }
    if (root == nullptr) {
        return;
    }
    playerRunAnimationClipIndex_ = bestClipIndex;
    playerInstance->activeClip = bestClipIndex;
    const SkeletalAnimationClip& clip = document_.mesh.skeletalAnimations[
        animationStart + bestClipIndex
    ];
    const EstimatedPlayerRunGait gait = estimatePlayerRunGait(
        document_.mesh,
        *root,
        *playerInstance,
        clip,
        playerModelAutoScale_
    );
    playerController_.configureRunGait(
        gait.cycleDurationSeconds,
        gait.groundSpeed,
        gait.footTractionSamples
    );
    std::cerr << "Configured Player run gait from " << clip.name
              << ": " << gait.cycleDurationSeconds << " s cycle, "
              << gait.groundSpeed << " m/s planted-foot speed\n";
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

std::optional<std::uint32_t> renderer_detail::findAnimationClip(
    const MeshData& mesh, const SkeletalAnimationInstance& instance, std::string_view name
) {
    for (std::uint32_t i = 0; i < instance.animationCount; ++i) {
        if (mesh.skeletalAnimations[instance.animationStart + i].name == name) return i;
    }
    return std::nullopt;
}

std::optional<std::uint32_t> renderer_detail::patrolAnimationClip(
    const MeshData& mesh, const SkeletalAnimationInstance& instance, std::string_view name, bool walking
) {
    if (name == "-") return std::nullopt;
    if (!name.empty()) {
        if (const auto clip = findAnimationClip(mesh, instance, name)) return clip;
    }
    const auto candidates = walking ? std::array{"Walk", "walk", "Run", "run"} :
        std::array{"Wait", "Idle", "wait", "idle"};
    for (const auto* candidate : candidates) {
        if (const auto clip = findAnimationClip(mesh, instance, candidate)) return clip;
    }
    return std::nullopt;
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

glm::mat4 Renderer::nodeManualTransform(const ModelNode& node) const {
    if (!hasNodeTransformSettings(node)) {
        return glm::mat4(1.0f);
    }

    const float safeModelScale = std::max(modelScale_, std::numeric_limits<float>::epsilon());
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
    const glm::mat4 localTransform =
        glm::translate(
            glm::mat4(1.0f),
            node.transformTranslation / safeModelScale
        ) *
        rotation *
        glm::scale(
            glm::mat4(1.0f),
            glm::vec3(std::max(node.transformScaleFactor, kMinimumModelScaleFactor))
        );

    // The imported geometry has already been flattened into model-root
    // coordinates. Conjugating the local transform keeps the selected node
    // as the pivot. The root uses the scene center to retain the previous
    // whole-model transform behavior.
    const glm::mat4 pivot = &node == &document_.mesh.hierarchy
        ? glm::translate(glm::mat4(1.0f), modelCenter_)
        : node.globalTransform;
    return pivot * localTransform * glm::inverse(pivot);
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

glm::mat4 Renderer::nodeAnimationTransform(
    const ModelNode& node,
    float elapsedSeconds
) const {
    if (!node.rotationAnimationEnabled) {
        return glm::mat4(1.0f);
    }

    const glm::vec3 rotationDegrees = node.rotationAnimationInitialDegrees +
        node.rotationAnimationSpeedDegrees * elapsedSeconds;
    const glm::mat4 rotation =
        glm::rotate(glm::mat4(1.0f), glm::radians(rotationDegrees.z), glm::vec3(0.0f, 0.0f, 1.0f)) *
        glm::rotate(glm::mat4(1.0f), glm::radians(rotationDegrees.y), glm::vec3(0.0f, 1.0f, 0.0f)) *
        glm::rotate(glm::mat4(1.0f), glm::radians(rotationDegrees.x), glm::vec3(1.0f, 0.0f, 0.0f));

    // The flattened vertex buffer is in model-root coordinates. Conjugating
    // the local rotation by the node's global transform makes the selected
    // node's own coordinate system the animation frame.
    return node.globalTransform * rotation * glm::inverse(node.globalTransform);
}

void renderer_detail::updateSkeletalMesh(
    MeshData& mesh, float deltaSeconds, std::uint32_t frameCount,
    const std::function<void(std::size_t, std::size_t)>& upload,
    const std::function<bool(SkeletalAnimationInstance&)>& configure
) {
    if (mesh.skeletalAnimationInstances.empty() ||
        mesh.bindPoseVertices.size() != mesh.vertices.size() ||
        mesh.skinSourceVertices.size() != mesh.vertices.size()) {
        return;
    }

    struct UpdatedVertexRange {
        std::size_t start = 0;
        std::size_t count = 0;
    };
    std::vector<UpdatedVertexRange> updatedVertexRanges;
    updatedVertexRanges.reserve(mesh.skeletalAnimationInstances.size());
    for (SkeletalAnimationInstance& instance : mesh.skeletalAnimationInstances) {
        auto playback = instance;
        const bool overridden = configure && configure(playback);
        const std::size_t vertexStart = instance.vertexStart;
        const std::size_t vertexCount = instance.vertexCount;
        if (vertexCount == 0 || vertexStart >= mesh.vertices.size() ||
            vertexCount > mesh.vertices.size() - vertexStart) {
            continue;
        }
        const std::size_t vertexEnd = vertexStart + vertexCount;
        const auto restoreBindPose = [&]() {
            if (!instance.bindPoseApplied) {
                std::copy_n(
                    mesh.bindPoseVertices.begin() + vertexStart,
                    vertexCount,
                    mesh.vertices.begin() + vertexStart
                );
                instance.bindPoseApplied = true;
                instance.bindPoseUploadFramesRemaining = frameCount;
            }
            if (instance.bindPoseUploadFramesRemaining > 0) {
                updatedVertexRanges.push_back({vertexStart, vertexCount});
                --instance.bindPoseUploadFramesRemaining;
            }
        };
        if (!playback.enabled) {
            restoreBindPose();
            continue;
        }

        if (instance.animationCount == 0 || instance.boneCount == 0) {
            restoreBindPose();
            continue;
        }
        const std::size_t animationStart = instance.animationStart;
        const std::size_t animationEnd = animationStart + instance.animationCount;
        if (animationStart >= mesh.skeletalAnimations.size() ||
            animationEnd > mesh.skeletalAnimations.size()) {
            restoreBindPose();
            continue;
        }
        const std::size_t clipIndex = std::min<std::size_t>(
            playback.activeClip,
            instance.animationCount - 1
        );
        const SkeletalAnimationClip& clip = mesh.skeletalAnimations[
            animationStart + clipIndex
        ];
        const double ticksPerSecond = clip.ticksPerSecond > 0.0
            ? clip.ticksPerSecond
            : 25.0;
        const double durationSeconds = clip.durationTicks > 0.0
            ? clip.durationTicks / ticksPerSecond
            : 0.0;
        if (playback.playing) {
            playback.timeSeconds += deltaSeconds * playback.playbackSpeed;
        }
        if (durationSeconds > 0.0) {
            if (playback.looping) {
                double wrappedTime = std::fmod(static_cast<double>(playback.timeSeconds), durationSeconds);
                if (wrappedTime < 0.0) wrappedTime += durationSeconds;
                playback.timeSeconds = static_cast<float>(wrappedTime);
            } else {
                playback.timeSeconds = std::clamp(playback.timeSeconds, 0.0f, static_cast<float>(durationSeconds));
            }
        } else {
            playback.timeSeconds = 0.0f;
        }
        if (!overridden) instance.timeSeconds = playback.timeSeconds;
        const double timeTicks = static_cast<double>(playback.timeSeconds) * ticksPerSecond;

        const ModelNode* root = findModelNodeById(mesh.hierarchy, instance.rootNodeId);
        if (root == nullptr) {
            for (ModelNode& additionalNode : mesh.additionalNodes) {
                root = findModelNodeById(additionalNode, instance.rootNodeId);
                if (root != nullptr) {
                    break;
                }
            }
        }
        if (root == nullptr) {
            restoreBindPose();
            continue;
        }
        std::unordered_map<std::uint32_t, const SkeletalAnimationChannel*> channels;
        channels.reserve(clip.channels.size());
        for (const SkeletalAnimationChannel& channel : clip.channels) {
            if (channel.nodeId != std::numeric_limits<std::uint32_t>::max()) {
                channels[channel.nodeId] = &channel;
            }
        }
        std::unordered_map<std::uint32_t, glm::mat4> animatedGlobals;
        const auto evaluateNode = [&channels, timeTicks, &animatedGlobals](
                                       const auto& self,
                                       const ModelNode& node,
                                       const glm::mat4& parentTransform
                                   ) -> void {
            const auto channelIt = channels.find(node.nodeId);
            const SkeletalAnimationChannel* channel = channelIt == channels.end()
                ? nullptr
                : channelIt->second;
            const glm::mat4 globalTransform = parentTransform * animatedLocalTransform(
                node,
                channel,
                timeTicks
            );
            animatedGlobals[node.nodeId] = globalTransform;
            for (const ModelNode& child : node.children) {
                self(self, child, globalTransform);
            }
        };
        evaluateNode(evaluateNode, *root, glm::mat4(1.0f));

        const std::size_t boneStart = instance.boneStart;
        if (boneStart >= mesh.skeletonBones.size()) {
            restoreBindPose();
            continue;
        }
        const std::size_t boneEnd = std::min<std::size_t>(
            mesh.skeletonBones.size(),
            boneStart + instance.boneCount
        );
        const std::size_t boneMatrixCount = boneEnd - boneStart;
        std::vector<glm::mat4> boneMatrices(boneMatrixCount, glm::mat4(1.0f));
        std::vector<glm::mat3> boneNormalMatrices(boneMatrixCount, glm::mat3(1.0f));
        std::vector<bool> validBoneMatrices(boneMatrixCount, false);
        for (std::size_t boneIndex = boneStart; boneIndex < boneEnd; ++boneIndex) {
            const SkeletonBone& bone = mesh.skeletonBones[boneIndex];
            const auto globalIt = animatedGlobals.find(bone.nodeId);
            const glm::mat4 animatedGlobal = globalIt == animatedGlobals.end()
                ? bone.bindPoseGlobalTransform
                : globalIt->second;
            const std::size_t localBoneIndex = boneIndex - boneStart;
            boneMatrices[localBoneIndex] =
                instance.globalInverseTransform * animatedGlobal * bone.offsetMatrix;
            boneNormalMatrices[localBoneIndex] = glm::transpose(
                glm::inverse(glm::mat3(boneMatrices[localBoneIndex]))
            );
            validBoneMatrices[localBoneIndex] = true;
        }

        for (std::size_t vertexIndex = vertexStart;
             vertexIndex < vertexEnd;
             ++vertexIndex) {
            Vertex& vertex = mesh.vertices[vertexIndex];
            const Vertex& sourceVertex = mesh.skinSourceVertices[vertexIndex];
            const float w0 = sourceVertex.boneWeights.x;
            const int b0 = sourceVertex.boneIndices.x;
            if (w0 >= 0.999f && sourceVertex.boneWeights.y <= 0.0f &&
                sourceVertex.boneWeights.z <= 0.0f && sourceVertex.boneWeights.w <= 0.0f &&
                b0 >= 0) {
                const std::size_t boneIndex = static_cast<std::size_t>(b0);
                if (boneIndex >= boneStart && boneIndex < boneEnd) {
                    const std::size_t localBoneIndex = boneIndex - boneStart;
                    if (validBoneMatrices[localBoneIndex]) {
                        vertex.position = glm::vec3(
                            boneMatrices[localBoneIndex] * glm::vec4(sourceVertex.position, 1.0f)
                        );
                        vertex.normal = glm::normalize(
                            boneNormalMatrices[localBoneIndex] * sourceVertex.normal
                        );
                        continue;
                    }
                }
            }
            glm::vec4 skinnedPosition(0.0f);
            glm::vec3 skinnedNormal(0.0f);
            float totalWeight = 0.0f;
            for (int influenceIndex = 0; influenceIndex < 4; ++influenceIndex) {
                const float weight = sourceVertex.boneWeights[influenceIndex];
                const int signedBoneIndex = sourceVertex.boneIndices[influenceIndex];
                if (weight <= 0.0f || signedBoneIndex < 0) {
                    continue;
                }
                const std::size_t boneIndex = static_cast<std::size_t>(signedBoneIndex);
                if (boneIndex < boneStart || boneIndex >= boneEnd) {
                    continue;
                }
                const std::size_t localBoneIndex = boneIndex - boneStart;
                if (!validBoneMatrices[localBoneIndex]) {
                    continue;
                }
                skinnedPosition += boneMatrices[localBoneIndex] * glm::vec4(
                    sourceVertex.position,
                    1.0f
                ) * weight;
                skinnedNormal += boneNormalMatrices[localBoneIndex] *
                    sourceVertex.normal * weight;
                totalWeight += weight;
            }
            if (totalWeight > std::numeric_limits<float>::epsilon()) {
                const float invTotalWeight = 1.0f / totalWeight;
                vertex.position = glm::vec3(skinnedPosition) * invTotalWeight;
                vertex.normal = glm::normalize(skinnedNormal * invTotalWeight);
            } else {
                const Vertex& bindVertex = mesh.bindPoseVertices[vertexIndex];
                vertex.position = bindVertex.position;
                vertex.normal = bindVertex.normal;
            }
        }
        updatedVertexRanges.push_back({vertexStart, vertexCount});
        instance.bindPoseApplied = false;
        instance.bindPoseUploadFramesRemaining = 0;
    }

    for (const auto& range : updatedVertexRanges) upload(range.start, range.count);
}

void Renderer::updateSkeletalAnimations(float deltaSeconds) {
    if (currentFrame_ >= vertexBuffers_.size()) return;
    const auto* selection = sceneEditMode_ ? selectedModelNode() : nullptr;
    const auto* preview = selection ? sceneModelResourceForNode(*selection) : nullptr;
    const auto configure = [this, preview](SkeletalAnimationInstance& instance) {
        if (preview && preview->rootNodeId == instance.ownerNodeId) return false;
        if (instance.ownerNodeId == kPlayerSceneNodeId) {
            const bool hasRunClip = playerRunAnimationClipIndex_.has_value() &&
                *playerRunAnimationClipIndex_ < instance.animationCount;
            const bool attacking = playerController_.attacking();
            const auto skillClip = attacking
                ? playerSkillAnimationClips_[static_cast<std::size_t>(playerController_.activeSkill())]
                : std::nullopt;
            const bool hasSkillClip = skillClip && *skillClip < instance.animationCount;
            const bool hasDashClip = playerController_.dashing() && playerDashAnimationClipIndex_ &&
                *playerDashAnimationClipIndex_ < instance.animationCount;
            instance.enabled = hasDashClip || hasSkillClip || (hasRunClip && playerController_.moving());
            instance.playing = false;
            instance.looping = !attacking && !hasDashClip;
            if (hasDashClip) {
                // Fit the opening lunge into the dash without playing the recovery pose mid-dash.
                instance.timeSeconds = std::min(playerDashClipDuration_, playerController_.dashAnimationTimeSeconds());
                instance.activeClip = *playerDashAnimationClipIndex_;
            } else if (hasSkillClip) {
                instance.timeSeconds = playerController_.attackAnimationTimeSeconds();
                instance.activeClip = *skillClip;
            } else if (hasRunClip) {
                instance.timeSeconds = playerController_.runAnimationTimeSeconds();
                instance.activeClip = *playerRunAnimationClipIndex_;
            }
            return true;
        }
        const auto patrol = enemyPatrols_.find(instance.ownerNodeId);
        if (patrol == enemyPatrols_.end() || !patrol->second.enabled) return false;
        const auto& state = patrol->second;
        const bool walking = state.walking;
        const auto clip = patrolAnimationClip(document_.mesh, instance, walking ? state.walkClip : state.idleClip, walking);
        instance.enabled = clip.has_value();
        instance.activeClip = clip.value_or(0);
        instance.playing = false;
        instance.looping = true;
        instance.timeSeconds = state.animationTime;
        return true;
    };
    updateSkeletalMesh(document_.mesh, deltaSeconds, static_cast<std::uint32_t>(vertexBuffers_.size()),
        [this](std::size_t start, std::size_t count) {
            vertexBuffers_[currentFrame_]->upload(
                document_.mesh.vertices.data() + start, sizeof(Vertex) * count, sizeof(Vertex) * start);
        }, configure);
}

void Renderer::capturePlayerAfterimage() {
    const ModelNode* player = findSceneNodeById(document_.mesh, kPlayerSceneNodeId);
    if (!player || !sceneNodeTransforms_.contains(kPlayerSceneNodeId)) return;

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

bool Renderer::translateSceneNode(ModelNode& node, const glm::mat4& parentTransform, const glm::vec3& movement) {
    // Convert normalized scene displacement to the node's authored pivot axes.
    const glm::mat3 basis(parentTransform * node.globalTransform);
    if (glm::determinant(basis) == 0.0f) return false;
    const glm::vec3 position = node.transformTranslation + glm::inverse(basis) * movement;
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) return false;
    node.transformTranslation = position;
    return true;
}

bool Renderer::updateEnemyPatrol(const ModelNode& node, glm::mat4& transform, bool visible, float deltaSeconds) {
    const auto patrol = enemyPatrols_.find(node.nodeId);
    if (patrol == enemyPatrols_.end()) return false;
    auto& state = patrol->second;
    const float routeLength = glm::length(state.offset);
    if (!state.enabled || !visible || sceneEditMode_ || routeLength < 0.01f) {
        state.distance = 0.0f;
        state.waitRemaining = 0.0f;
        state.animationTime = 0.0f;
        state.returning = false;
        state.walking = false;
        return false;
    }

    const glm::vec3 center(transform * glm::vec4((node.boundsMinimum + node.boundsMaximum) * 0.5f, 1.0f));
    const glm::vec2 start(center.x, center.z);
    const glm::vec2 direction = state.offset / routeLength;
    const bool wasWalking = state.walking;
    const bool wasReturning = state.returning;
    state.walking = false;
    if (state.waitRemaining > 0.0f) {
        state.waitRemaining = std::max(0.0f, state.waitRemaining - deltaSeconds);
    } else {
        const float end = state.returning ? 0.0f : routeLength;
        const float stride = state.speed * deltaSeconds;
        const float next = state.returning ? std::max(end, state.distance - stride)
            : std::min(end, state.distance + stride);
        const bool wantsToMove = next != state.distance;
        if (wantsToMove && (!terrainScene_ || terrainScene_->renderedHeightAtWorld(start + direction * next))) {
            state.walking = true;
            state.distance = next;
        }
        if (state.distance == end || (wantsToMove && !state.walking)) {
            state.returning = !state.returning;
            state.waitRemaining = state.wait;
        }
    }
    if (state.walking != wasWalking) state.animationTime = 0.0f;
    state.animationTime += deltaSeconds;

    const glm::vec2 position = start + direction * state.distance;
    glm::vec3 patrolCenter(position.x, center.y, position.y);
    if (terrainScene_) {
        const auto ground = terrainScene_->renderedHeightAtWorld(position);
        if (!ground) {
            state.walking = false;
            return false;
        }
        const glm::vec3 halfSize = (node.boundsMaximum - node.boundsMinimum) * 0.5f;
        const glm::vec3 verticalAxis(transform[0].y, transform[1].y, transform[2].y);
        patrolCenter.y = *ground + glm::dot(glm::abs(verticalAxis), halfSize);
    }
    // Finish the current stride facing the endpoint, then turn as the next leg starts.
    const bool facingReturn = !state.walking && state.waitRemaining > 0.0f ? !state.returning : wasReturning;
    const glm::vec2 facing = facingReturn ? -direction : direction;
    const float yaw = std::atan2(facing.x, facing.y) + glm::radians(state.facingOffsetDegrees);
    transform = glm::translate(glm::mat4(1.0f), patrolCenter) *
        glm::rotate(glm::mat4(1.0f), yaw, glm::vec3(0.0f, 1.0f, 0.0f)) *
        glm::translate(glm::mat4(1.0f), -center) * transform;
    return true;
}

void Renderer::updateModelGravity(
    ModelNode& node, const glm::mat4& parentTransform, glm::mat4& transform, bool visible, bool patrolControlled
) {
    const auto gravity = modelGravity_.find(node.nodeId);
    if (gravity == modelGravity_.end()) return;
    auto& lastTransform = gravity->second;
    if (!visible) {
        physicsWorld_->removeGravityBox(node.nodeId);
        lastTransform.reset();
        return;
    }

    const glm::vec3 center(transform * glm::vec4((node.boundsMinimum + node.boundsMaximum) * 0.5f, 1.0f));
    if (patrolControlled || !lastTransform || *lastTransform != transform) {
        const glm::vec3 halfSize = (node.boundsMaximum - node.boundsMinimum) * 0.5f;
        const glm::vec3 halfExtents = glm::max(glm::vec3(0.02f),
            glm::abs(glm::vec3(transform[0])) * halfSize.x +
            glm::abs(glm::vec3(transform[1])) * halfSize.y +
            glm::abs(glm::vec3(transform[2])) * halfSize.z);
        glm::vec3 bodyCenter = center;
        // An editor move or resize can place the box under a rising terrain surface.
        if (const auto ground = terrainScene_->renderedHeightAtWorld({center.x, center.z});
            ground && center.y - halfExtents.y < *ground - 0.03f) {
            bodyCenter.y = *ground + halfExtents.y + 0.02f;
        }
        physicsWorld_->placeGravityBox(node.nodeId, bodyCenter, halfExtents, patrolControlled);
    }
    if (patrolControlled) {
        // Restore the editable pose and a dynamic collider when play is paused.
        lastTransform.reset();
        return;
    }
    if (const auto position = physicsWorld_->gravityBoxRenderCenter(node.nodeId);
        position && *position != center &&
        translateSceneNode(node, parentTransform, (*position - center) * modelScale_)) {
        transform = parentTransform * nodeManualTransform(node);
    }
    lastTransform = transform;
}

void Renderer::updateSceneNodeTransforms(float elapsedSeconds, float deltaSeconds, const glm::vec3& editMovement,
    bool updateSkinning) {
    sceneNodeTransforms_.clear();
    sceneNodeRenderEnabled_.clear();

    const auto updateNode = [this, elapsedSeconds, deltaSeconds, &editMovement](
                                const auto& self,
                                ModelNode& node,
                                const glm::mat4& parentTransform,
                                bool parentRenderEnabled
                            ) -> void {
        glm::mat4 objectTransform = parentTransform;
        if (node.objectType == SceneObjectType::Player) {
            objectTransform *= playerVisualTransform();
        }
        if (editMovement != glm::vec3(0.0f) && selectedNode_ == document_.reference(node.nodeId)) {
            editorDirty_ |= translateSceneNode(node, objectTransform, editMovement);
        }
        const bool isTornadoPreview = node.nodeId == kTornadoPreviewNodeId;
        const bool renderEnabled = parentRenderEnabled && node.renderEnabled &&
            !document_.removed.contains(node.nodeId);
        glm::mat4 transform = isTornadoPreview
            ? tornadoPreviewTransform_
            : objectTransform * nodeManualTransform(node);
        const bool patrolControlled = !enemyPatrols_.empty() &&
            updateEnemyPatrol(node, transform, renderEnabled, deltaSeconds);
        if (terrainScene_ && !modelGravity_.empty()) {
            updateModelGravity(node, objectTransform, transform, renderEnabled, patrolControlled);
        }
        if (!isTornadoPreview && node.rotationAnimationEnabled) {
            // Parent animation is applied after child-local animation, so
            // transforms are accumulated in hierarchy order from root to leaf.
            transform *= nodeAnimationTransform(node, elapsedSeconds);
        }
        sceneNodeTransforms_.insert_or_assign(node.nodeId, transform);
        sceneNodeRenderEnabled_.insert_or_assign(node.nodeId, renderEnabled);
        for (ModelNode& child : node.children) {
            self(self, child, transform, renderEnabled);
        }
    };

    updateNode(updateNode, document_.mesh.hierarchy, glm::mat4(1.0f), true);
    for (ModelNode& node : document_.mesh.additionalNodes) {
        updateNode(updateNode, node, glm::mat4(1.0f), true);
    }
    if (updateSkinning) updateSkeletalAnimations(deltaSeconds);
}

glm::mat4 Renderer::transformForSceneNode(std::uint32_t nodeId) const {
    const auto transformIt = sceneNodeTransforms_.find(nodeId);
    return transformIt != sceneNodeTransforms_.end()
        ? transformIt->second
        : glm::mat4(1.0f);
}

bool Renderer::isSceneNodeRenderEnabled(std::uint32_t nodeId) const {
    if (document_.removed.contains(nodeId)) {
        return false;
    }
    const auto renderStateIt = sceneNodeRenderEnabled_.find(nodeId);
    if (renderStateIt != sceneNodeRenderEnabled_.end()) {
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
