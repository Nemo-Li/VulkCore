#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "vulkcore/Geometry/Vertex.hpp"
#include "vulkcore/Gameplay/PlayerSettings.hpp"

#include "vulkcore/Platform/WindowInput.hpp"

namespace VulkCore {

struct CapsuleMeshData {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
};

CapsuleMeshData createCapsuleMesh(
    float height,
    float radius,
    std::uint32_t radialSegments = 24,
    std::uint32_t hemisphereSegments = 8
);

class TerrainScene;
class PhysicsWorld;

struct PlayerCameraView {
    glm::vec3 position;
    glm::vec3 target;
};

class PlayerController {
public:
    static constexpr float kDashDurationSeconds = 0.25f;
    static constexpr float kDashDistance = 4.0f;

    void clear();
    void reset(
        const TerrainScene& terrain,
        PhysicsWorld& physics,
        const std::optional<glm::vec3>& spawnPosition = std::nullopt,
        bool clickToMove = false
    );
    bool teleport(
        const TerrainScene& terrain,
        PhysicsWorld& physics,
        const glm::vec2& worldPosition
    );
    bool moveSpawn(const TerrainScene& terrain, PhysicsWorld& physics, const glm::vec2& worldPosition);
    void configureRunGait(
        float cycleDurationSeconds,
        float groundSpeed,
        std::vector<float> footTractionSamples
    );
    void configureSkillAnimation(PlayerSkill skill, float durationSeconds);
    void configureBasicAttack(float clipSeconds);
    void update(
        Window* window,
        float deltaSeconds,
        PhysicsWorld& physics,
        bool keyboardCaptured,
        bool mouseCaptured,
        const GamepadInput& gamepad,
        const std::array<bool, kPlayerSkillCount>& skillEnabled,
        std::optional<std::uint32_t> dashTarget = std::nullopt,
        float movementFactor = 1.f
    );

    bool active() const { return active_; }
    bool clickToMoveEnabled() const { return clickToMove_; }
    float moveSpeedMultiplier() const { return moveSpeedMultiplier_; }
    void setMoveSpeedMultiplier(float multiplier);
    std::optional<float> cameraFollowDistance() const { return cameraFollowDistance_; }
    void setCameraFollowDistance(float distance);
    float cameraHeight() const;
    std::optional<float> configuredCameraHeight() const { return cameraHeight_; }
    void setCameraHeight(float height);
    void setFollowCameraAngles(float elevation, float yaw);
    void recenterFollowCamera();
    void setMoveDestination(const glm::vec2& destination);
    bool setAttackTarget(std::uint32_t id);
    void cancelMove();
    bool debugModeEnabled() const { return debugModeEnabled_; }
    void setDebugModeEnabled(bool enabled) { debugModeEnabled_ = enabled; }
    const glm::vec3& position() const { return position_; }
    const glm::vec3& spawnPosition() const { return spawnPosition_; }
    const glm::vec3& velocity() const { return velocity_; }
    bool grounded() const { return grounded_; }
    float facingYawRadians() const { return facingYawRadians_; }
    bool moving() const { return moving_; }
    bool dashing() const { return dashing_; }
    bool dashStarted() const { return dashStarted_; }
    float dashAnimationTimeSeconds() const { return dashAnimationTimeSeconds_; }
    float runAnimationTimeSeconds() const { return runAnimationTimeSeconds_; }
    void setAerialUltimate(bool enabled) { aerialUltimate_ = enabled; }
    bool airStriking() const { return aerialUltimate_ && activeSkill_ == PlayerSkill::R; }
    float airStrikePhase() const;
    bool beginBasicAttack();
    bool basicAttackStarted() const { return basicAttackStarted_; }
    bool basicAttacking() const { return basicAttacking_; }
    bool attacking() const { return basicAttacking() || activeSkill_ != PlayerSkill::None; }
    PlayerSkill activeSkill() const { return activeSkill_; }
    PlayerSkill triggeredSkill() const { return triggeredSkill_; }
    float attackAnimationTimeSeconds() const { return attackAnimationTimeSeconds_; }
    PlayerCameraView cameraView(const PhysicsWorld& physics) const;

private:
    struct FollowCameraPose {
        float yaw;
        float elevation;
        float distance;
    };

    FollowCameraPose desiredFollowCameraPose() const;
    float followCameraClearance(const PhysicsWorld& physics, float yaw, float distance) const;
    void updateFollowCamera(const PhysicsWorld& physics, float deltaSeconds, bool orbitInputActive);
    glm::vec3 horizontalForward() const;
    float currentFootTraction() const;
    void turnToward(glm::vec2 direction, float maximumTurn);
    std::optional<glm::vec2> updateAttackTarget(const PhysicsWorld& physics, float deltaSeconds);

    bool active_ = false;
    bool clickToMove_ = false;
    std::optional<glm::vec2> moveDestination_;
    std::optional<std::uint32_t> attackTarget_;
    bool debugModeEnabled_ = false;
    bool grounded_ = true;
    bool moving_ = false;
    bool jumpWasDown_ = false;
    bool aerialUltimate_ = false;
    bool dashWasDown_ = false;
    bool dashing_ = false;
    bool dashStarted_ = false;
    glm::vec2 dashDirection_{0.0f};
    float dashAnimationTimeSeconds_ = 0.0f;
    std::array<bool, kPlayerSkillCount> skillWasDown_{};
    float basicAttackClipSeconds_ = 0;
    bool basicAttacking_ = false;
    bool basicAttackStarted_ = false;
    PlayerSkill activeSkill_ = PlayerSkill::None;
    PlayerSkill triggeredSkill_ = PlayerSkill::None;
    bool lookWasDown_ = false;
    bool lookDragging_ = false;
    double lastCursorX_ = 0.0;
    double lastCursorY_ = 0.0;
    glm::vec3 spawnPosition_{0.0f};
    glm::vec3 position_{0.0f};
    glm::vec3 velocity_{0.0f};
    float facingYawRadians_ = 0.0f;
    float runAnimationTimeSeconds_ = 0.0f;
    float runCycleDurationSeconds_ = 0.0f;
    float runGroundSpeed_ = 0.0f;
    float moveSpeedMultiplier_ = PlayerSettings::kDefaultMoveSpeedMultiplier;
    float attackAnimationTimeSeconds_ = 0.0f;
    static constexpr std::array<float, kPlayerSkillCount> kDefaultSkillAnimationSeconds{0.72f, 0.6f, 1.05f, 0.85f};
    std::array<float, kPlayerSkillCount> skillAnimationSeconds_ = kDefaultSkillAnimationSeconds;
    std::vector<float> footTractionSamples_;
    std::optional<float> cameraFollowDistance_;
    std::optional<float> followElevation_;
    std::optional<float> cameraHeight_;
    std::optional<FollowCameraPose> followCameraPose_;
    float yawRadians_ = 0.0f;
    float cameraElevationRadians_ = 0.0f;
};

} // namespace VulkCore
