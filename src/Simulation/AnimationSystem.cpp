#include "vulkcore/Simulation/SimulationWorld.hpp"

#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/matrix_decompose.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <utility>
#include <cmath>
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
    double timeTicks,
    const SkeletalAnimationChannel* source = nullptr,
    double sourceTicks = 0,
    float progress = 1
) {
    if (!channel && !source) {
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

    struct Pose { glm::vec3 position, scale; glm::quat rotation; };
    const auto sample = [&](const SkeletalAnimationChannel* track, double ticks) -> Pose {
        if (!track) return {baseTranslation, baseScale, baseRotation};
        const auto pre = track->preBehavior, post = track->postBehavior;
        return {sampleVectorKeys(track->positionKeys, ticks, pre, post, baseTranslation),
            sampleVectorKeys(track->scalingKeys, ticks, pre, post, baseScale),
            sampleRotationKeys(track->rotationKeys, ticks, pre, post, baseRotation)};
    };
    auto pose = sample(channel, timeTicks);
    if (progress < 1) {
        const auto from = sample(source, sourceTicks);
        pose.position = glm::mix(from.position, pose.position, progress);
        pose.scale = glm::mix(from.scale, pose.scale, progress);
        pose.rotation = glm::slerp(from.rotation, pose.rotation, progress);
    }
    return glm::translate(glm::mat4(1.0f), pose.position) *
        glm::mat4_cast(pose.rotation) *
        glm::scale(glm::mat4(1.0f), pose.scale);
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
        // Spell1_Wind only animates accessories. Its zeroed body tracks collapse
        // the skeleton when evaluated as a standalone full-body pose.
        if (name == "spell1c") return 1100;
        if (name == "spell1b" || name == "spell1a") return 1050;
        if (name == "attack2") return 1000;
        if (name == "attack3") return 800;
        break;
    case PlayerSkill::W:
        if (name == "yasuospell2anm") return 1000;
        if (name == "attack3") return 900;
        break;
    case PlayerSkill::E:
        if (name == "spell3" || name == "spell3model") return 1100;
        if (name == "attack4") return 1000;
        if (name == "attack3") return 900;
        break;
    case PlayerSkill::R:
        if (name == "spell4" || name == "spell4model") return 1100;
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
    const float playerHeight = PlayerSettings::kBotwLinkHeight;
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

PlayerAnimationSetup preparePlayerAnimation(MeshData& mesh, float modelAutoScale) {
    PlayerAnimationSetup setup;
    SkeletalAnimationInstance* playerInstance = nullptr;
    for (SkeletalAnimationInstance& instance : mesh.skeletalAnimationInstances) {
        if (instance.ownerNodeId == kPlayerSceneNodeId) {
            playerInstance = &instance;
            break;
        }
    }
    if (playerInstance == nullptr) {
        return setup;
    }

    // The simulation selects the player clip each frame.
    playerInstance->enabled = false;
    playerInstance->playing = false;
    playerInstance->looping = true;
    playerInstance->timeSeconds = 0.0f;
    playerInstance->bindPoseApplied = true;
    playerInstance->bindPoseUploadFramesRemaining = 0;

    const std::size_t animationStart = playerInstance->animationStart;
    const std::size_t animationEnd = animationStart + playerInstance->animationCount;
    if (playerInstance->animationCount == 0 ||
        animationStart >= mesh.skeletalAnimations.size() ||
        animationEnd > mesh.skeletalAnimations.size()) {
        return setup;
    }
    int bestScore = -1;
    int bestDashScore = 0;
    std::uint32_t bestClipIndex = 0;
    std::array<int, kPlayerSkillCount> bestSkillScores;
    bestSkillScores.fill(-1);
    for (std::uint32_t clipIndex = 0; clipIndex < playerInstance->animationCount; ++clipIndex) {
        const auto& clip = mesh.skeletalAnimations[animationStart + clipIndex];
        const std::string normalized = normalizedAnimationName(clip.name);
        const double rate = clip.ticksPerSecond > 0 ? clip.ticksPerSecond : 25.0;
        PlayerIdle::Clip idleClip{clipIndex, static_cast<float>(clip.durationTicks / rate)};
        if (idleClip.duration > 0) {
            if (normalized == "attack1" || (!setup.clips.basicAttack && normalized == "attack2")) {
                setup.clips.basicAttack = clipIndex;
                setup.clips.basicAttackDuration = idleClip.duration;
            }
            auto& idle = setup.clips.idle;
            if (normalized == "yasuoidle1anm" || normalized == "idle1" || normalized == "idle") {
                idle.basic = idleClip;
            } else if (normalized == "yasuoidle2anm" || normalized == "yasuoskin01idle2anm") {
                idle.variants.push_back(idleClip);
            } else if (normalized == "joke" || normalized == "taunt" || normalized == "laugh" ||
                       normalized == "yasuoskin01danceloopanm") {
                idleClip.gesture = normalized == "joke" ? PlayerGesture::Joke :
                    normalized == "taunt" ? PlayerGesture::Taunt :
                    normalized == "laugh" ? PlayerGesture::Laugh : PlayerGesture::Dance;
                idle.gestures.push_back(idleClip);
            }
        }
        const int dashScore = normalized == "spell3" || normalized == "spell3model" ? 2
            : (normalized == "dash" || normalized == "dashfront" ? 1 : 0);
        if (dashScore > bestDashScore) {
            bestDashScore = dashScore;
            setup.clips.dash = clipIndex;
            const double ticksPerSecond = clip.ticksPerSecond > 0.0 ? clip.ticksPerSecond : 25.0;
            setup.clips.dashDuration = static_cast<float>(clip.durationTicks / ticksPerSecond);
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
                setup.clips.skills[index] = clipIndex;
            }
        }
    }
    for (std::size_t index = 0; index < setup.clips.skills.size(); ++index) {
        if (!setup.clips.skills[index]) continue;
        const auto& clip = mesh.skeletalAnimations[animationStart + *setup.clips.skills[index]];
        const double ticksPerSecond = clip.ticksPerSecond > 0.0 ? clip.ticksPerSecond : 25.0;
        if (index == static_cast<std::size_t>(PlayerSkill::R)) {
            const auto name = normalizedAnimationName(clip.name);
            setup.clips.aerialUltimate = name == "spell4" || name == "spell4model";
        }
        setup.skillDurations[index] = static_cast<float>(clip.durationTicks / ticksPerSecond);
    }
    if (bestScore < 0) return setup;

    const ModelNode* root = nullptr;
    for (ModelNode& node : mesh.additionalNodes) {
        root = findModelNodeById(node, playerInstance->rootNodeId);
        if (root != nullptr) {
            break;
        }
    }
    if (root == nullptr) {
        return setup;
    }
    setup.clips.run = bestClipIndex;
    playerInstance->activeClip = bestClipIndex;
    const SkeletalAnimationClip& clip = mesh.skeletalAnimations[
        animationStart + bestClipIndex
    ];
    auto gait = estimatePlayerRunGait(
        mesh,
        *root,
        *playerInstance,
        clip,
        modelAutoScale
    );
    setup.cycleDurationSeconds = gait.cycleDurationSeconds;
    setup.groundSpeed = gait.groundSpeed;
    setup.footTractionSamples = std::move(gait.footTractionSamples);
    return setup;
}

std::optional<std::uint32_t> findAnimationClip(
    const MeshData& mesh, const SkeletalAnimationInstance& instance, std::string_view name
) {
    if (instance.animationStart > mesh.skeletalAnimations.size() ||
        instance.animationCount > mesh.skeletalAnimations.size() - instance.animationStart) return std::nullopt;
    for (std::uint32_t i = 0; i < instance.animationCount; ++i) {
        if (mesh.skeletalAnimations[instance.animationStart + i].name == name) return i;
    }
    return std::nullopt;
}

std::optional<std::uint32_t> patrolAnimationClip(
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

static SkinMatrix skinMatrix(const SkeletonBone& bone) {
    const auto position = bone.animatedSocket * bone.offsetMatrix;
    return {position, glm::mat4(glm::transpose(glm::inverse(glm::mat3(position))))};
}

static void skinVertices(MeshData& mesh, const SkeletalAnimationInstance& instance,
                         std::span<const SkinMatrix> palette) {
    const std::size_t vertexStart = instance.vertexStart;
    const auto vertexEnd = vertexStart + instance.vertexCount;
    const std::size_t boneStart = instance.boneStart;
    const auto boneEnd = boneStart + palette.size();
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
                vertex.position = glm::vec3(
                    palette[localBoneIndex].position * glm::vec4(sourceVertex.position, 1.0f)
                );
                vertex.normal = glm::normalize(
                    glm::mat3(palette[localBoneIndex].normal) * sourceVertex.normal
                );
                continue;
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
            skinnedPosition += palette[localBoneIndex].position * glm::vec4(
                sourceVertex.position,
                1.0f
            ) * weight;
            skinnedNormal += glm::mat3(palette[localBoneIndex].normal) *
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
}

// Reconstruct a CPU snapshot without advancing the clip or changing socket state.
void materializePose(MeshData& mesh, const SkeletalAnimationInstance& instance) {
    if (instance.bindPoseApplied || instance.boneStart >= mesh.skeletonBones.size() ||
        instance.vertexStart > mesh.vertices.size() || instance.vertexCount > mesh.vertices.size() - instance.vertexStart ||
        mesh.skinSourceVertices.size() != mesh.vertices.size() || mesh.bindPoseVertices.size() != mesh.vertices.size()) return;
    const auto count = std::min<std::size_t>(instance.boneCount, mesh.skeletonBones.size() - instance.boneStart);
    std::vector<SkinMatrix> palette(count);
    for (std::size_t i = 0; i < count; ++i) palette[i] = skinMatrix(mesh.skeletonBones[instance.boneStart + i]);
    skinVertices(mesh, instance, palette);
}

std::vector<VertexRange> updateSkeletalMesh(
    MeshData& mesh, float deltaSeconds, std::uint32_t frameCount,
    const std::function<bool(SkeletalAnimationInstance&)>& configure, const SkinningSink& skin,
    const std::optional<ClipBlend>& blend
) {
    if (mesh.skeletalAnimationInstances.empty() ||
        mesh.bindPoseVertices.size() != mesh.vertices.size() ||
        mesh.skinSourceVertices.size() != mesh.vertices.size()) {
        return {};
    }

    std::vector<VertexRange> updatedVertexRanges;
    updatedVertexRanges.reserve(mesh.skeletalAnimationInstances.size());
    std::vector<SkinMatrix> palette;
    for (SkeletalAnimationInstance& instance : mesh.skeletalAnimationInstances) {
        auto playback = instance;
        const bool overridden = configure && configure(playback);
        const std::size_t vertexStart = instance.vertexStart;
        const std::size_t vertexCount = instance.vertexCount;
        if (vertexCount == 0 || vertexStart >= mesh.vertices.size() ||
            vertexCount > mesh.vertices.size() - vertexStart) {
            continue;
        }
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
        decltype(channels) sourceChannels;
        float progress = 1;
        double sourceTicks = 0;
        if (blend && blend->ownerNodeId == instance.ownerNodeId && blend->sourceClip < instance.animationCount) {
            const auto& source = mesh.skeletalAnimations[animationStart + blend->sourceClip];
            sourceTicks = std::min(source.durationTicks,
                blend->sourceTime * (source.ticksPerSecond > 0 ? source.ticksPerSecond : 25.0));
            progress = glm::smoothstep(0.f, 1.f, blend->progress);
            sourceChannels.reserve(source.channels.size());
            for (const auto& track : source.channels) sourceChannels[track.nodeId] = &track;
        }
        std::unordered_map<std::uint32_t, glm::mat4> animatedGlobals;
        const auto evaluateNode = [&](
                                       const auto& self,
                                       const ModelNode& node,
                                       const glm::mat4& parentTransform
                                   ) -> void {
            const auto channelIt = channels.find(node.nodeId);
            const SkeletalAnimationChannel* channel = channelIt == channels.end()
                ? nullptr
                : channelIt->second;
            const auto source = sourceChannels.empty() ? sourceChannels.end() : sourceChannels.find(node.nodeId);
            const glm::mat4 globalTransform = parentTransform * animatedLocalTransform(node, channel, timeTicks,
                source == sourceChannels.end() ? nullptr : source->second, sourceTicks, progress);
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
        palette.resize(boneEnd - boneStart);
        for (std::size_t boneIndex = boneStart; boneIndex < boneEnd; ++boneIndex) {
            auto& bone = mesh.skeletonBones[boneIndex];
            const auto globalIt = animatedGlobals.find(bone.nodeId);
            const glm::mat4 animatedGlobal = globalIt == animatedGlobals.end()
                ? bone.bindPoseGlobalTransform
                : globalIt->second;
            bone.animatedSocket = instance.globalInverseTransform * animatedGlobal;
            palette[boneIndex - boneStart] = skinMatrix(bone);
        }

        if (!skin || !skin(instance, palette)) {
            skinVertices(mesh, instance, palette);
            updatedVertexRanges.push_back({vertexStart, vertexCount});
        }
        instance.bindPoseApplied = false;
        instance.bindPoseUploadFramesRemaining = 0;
    }

    return updatedVertexRanges;
}

std::optional<glm::mat4> boneSocket(const MeshData& mesh, const SkeletalAnimationInstance& instance,
    std::string_view name) {
    const std::size_t start = instance.boneStart;
    const auto end = std::min(mesh.skeletonBones.size(), start + instance.boneCount);
    for (auto i = start; i < end; ++i) {
        const auto& bone = mesh.skeletonBones[i];
        if (bone.name == name) {
            return instance.bindPoseApplied ? instance.globalInverseTransform * bone.bindPoseGlobalTransform
                                            : bone.animatedSocket;
        }
    }
    return std::nullopt;
}

void PlayerIdle::update(bool resting, float deltaSeconds) {
    if (!resting || !basic) {
        current.reset();
        elapsed = time = 0;
        gesture = false;
        return;
    }

    constexpr float variantStart = 10;
    constexpr float gestureStart = 30;
    const float previous = elapsed;
    const float dt = std::max(0.f, deltaSeconds);
    // Keep the stage timer bounded so long idle sessions retain sub-frame precision.
    elapsed = std::min(gestureStart, previous + dt);
    time += dt;
    if (elapsed < variantStart || variants.empty()) {
        current = basic;
        time = std::fmod(time, basic->duration);
        return;
    }

    const auto choose = [&](bool playGesture) {
        gesture = playGesture;
        const auto& pool = gesture ? gestures : variants;
        current = pool[std::uniform_int_distribution<std::size_t>(0, pool.size() - 1)(random)];
    };
    if (previous < gestureStart && elapsed >= gestureStart && !gestures.empty()) {
        choose(true);
        time = previous + dt - gestureStart;
    } else if (previous < variantStart) {
        choose(false);
        time = previous + dt - variantStart;
    }
    while (time >= current->duration) {
        time -= current->duration;
        choose(elapsed >= gestureStart && !gestures.empty() && !gesture);
    }
}

std::vector<VertexRange> SimulationWorld::updateAnimations(SceneDocument& document, float deltaSeconds,
    std::uint32_t frameCount, const PlayerController& player, std::optional<std::uint32_t> preview,
    const SkinningSink& skin) {
    auto& mesh = document.mesh;
    const auto configure = [&](SkeletalAnimationInstance& instance) {
        if (preview == instance.ownerNodeId) return false;
        if (instance.ownerNodeId == kPlayerSceneNodeId) {
            const bool hasRunClip = playerClips.run.has_value() &&
                *playerClips.run < instance.animationCount;
            const bool attacking = player.attacking();
            const auto skillClip = player.basicAttacking() ? playerClips.basicAttack : attacking
                ? playerClips.skills[static_cast<std::size_t>(player.activeSkill())]
                : std::nullopt;
            const bool hasSkillClip = skillClip && *skillClip < instance.animationCount;
            const bool hasDashClip = player.dashing() && playerClips.dash &&
                *playerClips.dash < instance.animationCount;
            auto& idle = playerClips.idle;
            idle.update(player.active() && player.grounded() && !player.moving() &&
                !attacking && !player.dashing(), deltaSeconds);
            instance.enabled = hasDashClip || hasSkillClip || (hasRunClip && player.moving()) ||
                idle.current.has_value();
            instance.playing = false;
            instance.looping = !attacking && !hasDashClip;
            if (hasDashClip) {
                // Fit the opening lunge into the dash without playing the recovery pose mid-dash.
                instance.timeSeconds = std::min(playerClips.dashDuration, player.dashAnimationTimeSeconds());
                instance.activeClip = *playerClips.dash;
            } else if (hasSkillClip) {
                instance.timeSeconds = player.attackAnimationTimeSeconds();
                instance.activeClip = *skillClip;
            } else if (idle.current) {
                instance.timeSeconds = idle.time;
                instance.activeClip = idle.current->index;
            } else if (hasRunClip) {
                instance.timeSeconds = player.runAnimationTimeSeconds();
                instance.activeClip = *playerClips.run;
            }
            return true;
        }
        const auto patrol = document.patrols.find(instance.ownerNodeId);
        if (patrol == document.patrols.end() || !patrol->second.enabled) return false;
        const auto it = patrolStates.find(instance.ownerNodeId);
        const auto state = it == patrolStates.end() ? PatrolState{} : it->second;
        const bool handling = state.equipment && state.equipment->handling();
        if (handling || state.swing) {
            const bool shield = handling && state.equipment->shieldClip();
            const auto name = !handling ? "Attack_Small" : shield ? "Weapon_Catch_Shield" : "Weapon_Catch";
            if (const auto clip = findAnimationClip(mesh, instance, name)) {
                instance.enabled = true;
                instance.playing = instance.looping = false;
                instance.activeClip = *clip;
                instance.timeSeconds = handling
                    ? state.equipment->time - (shield ? CampEquipment::duration : 0.f) : state.swing->time;
                return true;
            }
        }
        if (state.attack) {
            const float time = state.attack->time;
            const bool grabbing = time < StoneAttack::windup;
            const auto clip = findAnimationClip(mesh, instance, grabbing ? "Catch_Stone" : "Attack_Throw");
            if (clip) {
                instance.enabled = true;
                instance.playing = instance.looping = false;
                instance.activeClip = *clip;
                instance.timeSeconds = grabbing ? time : time - StoneAttack::windup + StoneAttack::throwStart;
                return true;
            }
        }
        const bool walking = state.walking;
        const auto& idle = patrol->second.idleClip;
        const auto clip = patrolAnimationClip(mesh, instance,
            walking ? patrol->second.walkClip : state.engaged ? "Wait_Battle" : idle, walking);
        instance.enabled = clip.has_value();
        instance.activeClip = clip.value_or(0);
        instance.playing = false;
        instance.looping = true;
        instance.timeSeconds = state.animationTime;
        return true;
    };
    // Fade from the last displayed E pose into the first strides or swing, in local bone space.
    auto& exit = playerClips.dashExit;
    const auto eClip = playerClips.skills[static_cast<std::size_t>(PlayerSkill::E)];
    if (!player.active() || player.dashing() || preview == kPlayerSceneNodeId) exit.reset();
    else if (player.activeSkill() == PlayerSkill::E && eClip)
        exit = ClipBlend{kPlayerSceneNodeId, *eClip, player.attackAnimationTimeSeconds(), 0};
    else if (exit) {
        exit->progress += deltaSeconds / 0.1f;
        if (exit->progress >= 1 || player.activeSkill() != PlayerSkill::None) exit.reset();
    }
    auto ranges = updateSkeletalMesh(mesh, deltaSeconds, frameCount, configure, skin,
        exit && exit->progress > 0 ? exit : std::nullopt);
    // Apply after both patrol contact correction and this frame's pose evaluation.
    for (const auto& a : document.attachments) {
        const auto* model = document.resolve(document.reference(a.model));
        if (!model) continue;
        std::optional<glm::mat4> socket;
        const auto owner = transforms.find(a.owner);
        const auto patrol = patrolStates.find(a.owner);
        const bool throwing = a.bone == "Weapon_L" && patrol != patrolStates.end() &&
            patrol->second.attack && patrol->second.attack->time >= StoneAttack::grab &&
            patrol->second.attack->time < StoneAttack::release;
        glm::mat4 mount(1);
        const auto* gear = patrol != patrolStates.end() && patrol->second.equipment
            ? &*patrol->second.equipment : nullptr;
        const bool shield = gear && gear->shield == a.model && gear->shieldOnGround();
        const bool grounded = (shield || (gear && gear->weapon == a.model && gear->onGround())) &&
            owner != transforms.end() && visibility[a.owner];
        if (grounded) {
            const float scale = glm::length(glm::vec3(owner->second[1])) * a.scale;
            auto position = shield ? gear->shieldPosition : gear->position;
            // Shield face down, blade pointing away from the shield.
            position.y += (0.02f - (shield ? model->boundsMinimum.y : model->boundsMinimum.x)) * scale;
            mount = glm::translate(mount, position);
            mount = glm::rotate(mount, std::atan2(gear->facing.x, gear->facing.y), glm::vec3(0, 1, 0));
            if (!shield) mount = glm::rotate(mount, glm::radians(90.f), glm::vec3(0, 0, 1));
            mount = glm::scale(mount, glm::vec3(scale));
        } else if (a.equipped && !throwing && owner != transforms.end() && visibility[a.owner]) {
            for (const auto& instance : mesh.skeletalAnimationInstances) {
                if (instance.ownerNodeId != a.owner) continue;
                socket = boneSocket(mesh, instance, a.bone);
                if (socket) break;
            }
        }
        if (socket) {
            mount = glm::translate(owner->second * *socket, a.translation);
            for (int axis = 2; axis >= 0; --axis) {
                mount = glm::rotate(mount, glm::radians(a.rotationDegrees[axis]), glm::mat3(1)[axis]);
            }
            mount = glm::scale(mount, glm::vec3(a.scale));
        }
        const auto apply = [&](const auto& self, const ModelNode& part) -> void {
            if (!socket && !grounded) visibility[part.nodeId] = false;
            else if (auto it = transforms.find(part.nodeId); it != transforms.end()) {
                it->second = mount * it->second;
            }
            for (const auto& child : part.children) self(self, child);
        };
        apply(apply, *model);
    }
    return ranges;
}

} // namespace VulkCore
