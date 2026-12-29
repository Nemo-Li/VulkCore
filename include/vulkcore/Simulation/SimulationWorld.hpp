#pragma once

#include "vulkcore/Gameplay/Player.hpp"
#include "vulkcore/Scene/SceneDocument.hpp"

#include <functional>
#include <random>

namespace VulkCore {

class PhysicsWorld;

inline constexpr float kMinimumModelScaleFactor = 0.1f;
inline constexpr std::uint32_t kPlayerSceneNodeId = 0xE2000000u;

struct StoneAttack {
    // Catch_Stone lifts the stone for inspection. Cut to the raised arm in Attack_Throw.
    static constexpr float grab = 18 / 30.f;
    static constexpr float windup = 44 / 30.f;
    static constexpr float throwStart = 28 / 30.f;
    static constexpr float release = windup + 12 / 30.f;
    static constexpr float duration = windup + 32 / 30.f;
    float time = 0;
    glm::vec2 facing{0, 1};
    glm::vec3 target{0};
    glm::vec3 origin{0};
    float flight = 0;
    std::optional<float> impactTime;
    glm::vec3 position{0};
};

struct Mushroom {
    glm::vec3 foot;
    float age = 0;
    std::optional<float> blastAge;
};

struct Roamer {
    glm::vec2 position;
    glm::vec2 heading{0, 1};
    float remaining = 0;
    double plantIn = 0;
};

struct PatrolState {
    std::optional<Roamer> roamer;
    float distance = 0.0f;
    float waitRemaining = 0.0f;
    float animationTime = 0.0f;
    bool returning = false;
    bool walking = false;
    float cooldown = 0;
    std::optional<StoneAttack> attack;
};

struct TransformInput {
    float elapsedSeconds = 0;
    float deltaSeconds = 0;
    float modelScale = 1;
    glm::vec3 modelCenter{0};
    glm::mat4 playerTransform{1};
    std::optional<std::uint32_t> previewNode;
    glm::mat4 previewTransform{1};
    bool editing = false;
    std::optional<NodeRef> selected;
    glm::vec3 editMovement{0};
    std::function<std::optional<float>(glm::vec2)> groundHeight;
    PhysicsWorld* physics = nullptr;
    std::optional<glm::vec3> playerPosition;
    std::optional<glm::vec3> playerSpawn;
};

struct VertexRange {
    std::size_t start;
    std::size_t count;
};

struct PlayerIdle {
    struct Clip {
        std::uint32_t index;
        float duration;
        PlayerGesture gesture = PlayerGesture::None;
    };
    std::optional<Clip> basic;
    std::vector<Clip> variants;
    std::vector<Clip> gestures;

    std::optional<Clip> current;
    float elapsed = 0;
    float time = 0;
    bool gesture = false;
    std::minstd_rand random{42}; // Reproducible simulation replays.

    void update(bool resting, float deltaSeconds);
};

struct PlayerClips {
    PlayerIdle idle;
    std::optional<std::uint32_t> basicAttack;
    float basicAttackDuration = 0;
    std::optional<std::uint32_t> run;
    std::optional<std::uint32_t> dash;
    float dashDuration = 0;
    bool aerialUltimate = false;
    std::array<std::optional<std::uint32_t>, kPlayerSkillCount> skills{};
};

struct PlayerAnimationSetup {
    PlayerClips clips;
    std::array<std::optional<float>, kPlayerSkillCount> skillDurations{};
    float cycleDurationSeconds = 0;
    float groundSpeed = 0;
    std::vector<float> footTractionSamples;
};

PlayerAnimationSetup preparePlayerAnimation(MeshData& mesh, float modelAutoScale);
bool translateSceneNode(ModelNode& node, const glm::mat4& parentTransform, const glm::vec3& movement);
glm::mat4 nodeManualTransform(const ModelNode& node, const ModelNode& root,
    const glm::vec3& modelCenter, float modelScale);
std::optional<std::uint32_t> findAnimationClip(const MeshData& mesh, const SkeletalAnimationInstance& instance,
    std::string_view name);
std::optional<std::uint32_t> patrolAnimationClip(const MeshData& mesh, const SkeletalAnimationInstance& instance,
    std::string_view name, bool walking);
std::vector<VertexRange> updateSkeletalMesh(MeshData& mesh, float deltaSeconds, std::uint32_t frameCount,
    const std::function<bool(SkeletalAnimationInstance&)>& configure = {});

std::optional<glm::mat4> boneSocket(const MeshData& mesh, const SkeletalAnimationInstance& instance,
    std::string_view name);

class SimulationWorld {
public:
    std::unordered_map<std::uint32_t, PatrolState> patrolStates;
    std::unordered_map<std::uint32_t, std::optional<glm::mat4>> gravity;
    std::unordered_map<std::uint32_t, glm::mat4> transforms;
    std::unordered_map<std::uint32_t, bool> visibility;
    PlayerClips playerClips;
    std::minstd_rand patrolRandom{42};
    std::vector<Mushroom> mushrooms;
    std::optional<glm::vec3> previousFoot;
    float slowSeconds = 0;
    float movementFactor() const { return slowSeconds > 0 ? 0.6f : 1.f; }
    void updateMushrooms(const TransformInput& input);

    // Only a successful editor translation dirties the document.
    bool updateTransforms(SceneDocument& document, const TransformInput& input);
    std::vector<VertexRange> updateAnimations(SceneDocument& document, float deltaSeconds,
        std::uint32_t frameCount, const PlayerController& player, std::optional<std::uint32_t> preview);
};

} // namespace VulkCore
