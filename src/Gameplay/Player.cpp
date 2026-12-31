#include "vulkcore/Gameplay/Player.hpp"

#include "vulkcore/Platform/WindowInput.hpp"

#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace VulkCore {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kPlayerTurnSpeed = 10.0f;
constexpr float kAttackTurnSpeed = 23.0f;
constexpr float kDashRecoverySeconds = 0.13f;
constexpr float kSwordReach = 1.15f; // Gap between the two capsules.
constexpr float kBasicAttackPeriod = 0.75f;
constexpr float kJumpSpeed = 6.2f;
constexpr float kClickToMoveSpeedMultiplier = 2.0f;
constexpr float kSprintSpeedMultiplier = 2.5f;
constexpr float kDebugMovementSpeedMultiplier = 4.0f;
constexpr float kDebugAscentSpeed = 6.0f;
constexpr float kPlayerTerrainClearance = 0.025f;
constexpr float kMouseSensitivity = 0.006f;
constexpr float kGamepadLookSpeed = 2.5f; // Radians per second at full tilt.
constexpr float kDefaultOrbitCameraHeight = 0.92f;
constexpr float kCameraCollisionRadius = 0.25f;
// Negative orbit elevation lets the player tilt up toward the sky. The terrain sweep still limits the camera arm.
constexpr float kMinCameraElevation = -35.0f * kPi / 180.0f;
constexpr float kMaxCameraElevation = 65.0f * kPi / 180.0f;
constexpr float kInitialCameraElevation = 15.0f * kPi / 180.0f;
constexpr float kFollowCameraElevation = 18.0f * kPi / 180.0f;
constexpr float kDefaultFollowCameraHeight = 3.0f;
constexpr float kFollowCameraTurnSpeed = 3.0f; // Radians per second.
constexpr float kFollowCameraTurnResponse = 8.0f;
constexpr float kFollowCameraArmResponse = 7.0f;
constexpr float kCameraDistance = 5.0f;
constexpr float kClickToMoveCameraElevation = 52.0f * kPi / 180.0f;
constexpr float kClickToMoveCameraDistance = 13.0f;
constexpr float kFallbackRunCycleSeconds = 0.9f;
constexpr float kFallbackRunStrideHeightRatio = 1.3f;

glm::vec3 forwardFromYaw(float yaw) {
    return glm::normalize(glm::vec3(std::sin(yaw), 0.0f, std::cos(yaw)));
}

std::optional<float> playerGroundHeight(
    const TerrainScene& terrain,
    const glm::vec2& position
) {
    std::optional<float> maximumHeight = terrain.renderedHeightAtWorld(position);
    constexpr int kDirectionCount = 16;
    constexpr int kRingCount = 2;
    for (int ring = 1; ring <= kRingCount; ++ring) {
        const float radius = PlayerSettings::kBotwLinkRadius *
            static_cast<float>(ring) / static_cast<float>(kRingCount);
        for (int directionIndex = 0;
             directionIndex < kDirectionCount;
             ++directionIndex) {
            const float angle = 2.0f * kPi *
                static_cast<float>(directionIndex) /
                static_cast<float>(kDirectionCount);
            const glm::vec2 probePosition = position + radius * glm::vec2(
                std::cos(angle),
                std::sin(angle)
            );
            const std::optional<float> height =
                terrain.renderedHeightAtWorld(probePosition);
            if (height.has_value() &&
                (!maximumHeight.has_value() || *height > *maximumHeight)) {
                maximumHeight = height;
            }
        }
    }
    if (maximumHeight.has_value()) {
        *maximumHeight += kPlayerTerrainClearance;
    }
    return maximumHeight;
}

} // namespace

CapsuleMeshData createCapsuleMesh(
    float height,
    float radius,
    std::uint32_t radialSegments,
    std::uint32_t hemisphereSegments
) {
    height = std::max(height, 0.01f);
    radius = std::clamp(radius, 0.005f, height * 0.5f);
    radialSegments = std::max(radialSegments, 3u);
    hemisphereSegments = std::max(hemisphereSegments, 2u);

    struct Ring {
        float y = 0.0f;
        float radius = 0.0f;
        float normalY = 0.0f;
        float normalRadius = 0.0f;
    };
    std::vector<Ring> rings;
    rings.push_back({0.0f, 0.0f, -1.0f, 0.0f});

    for (std::uint32_t index = 1; index <= hemisphereSegments; ++index) {
        const float angle = -0.5f * kPi + 0.5f * kPi *
            static_cast<float>(index) / static_cast<float>(hemisphereSegments);
        rings.push_back({
            radius + std::sin(angle) * radius,
            std::cos(angle) * radius,
            std::sin(angle),
            std::cos(angle)
        });
    }

    const float cylinderHeight = height - radius * 2.0f;
    if (cylinderHeight > 0.0001f) {
        rings.push_back({height - radius, radius, 0.0f, 1.0f});
    }

    for (std::uint32_t index = 1; index <= hemisphereSegments; ++index) {
        const float angle = 0.5f * kPi *
            static_cast<float>(index) / static_cast<float>(hemisphereSegments);
        rings.push_back({
            height - radius + std::sin(angle) * radius,
            std::cos(angle) * radius,
            std::sin(angle),
            std::cos(angle)
        });
    }
    rings.push_back({height, 0.0f, 1.0f, 0.0f});

    CapsuleMeshData mesh;
    mesh.vertices.reserve(rings.size() * radialSegments);
    for (std::size_t ringIndex = 0; ringIndex < rings.size(); ++ringIndex) {
        const Ring& ring = rings[ringIndex];
        for (std::uint32_t segment = 0; segment < radialSegments; ++segment) {
            const float angle = 2.0f * kPi * static_cast<float>(segment) /
                static_cast<float>(radialSegments);
            const float cosine = std::cos(angle);
            const float sine = std::sin(angle);
            const glm::vec3 normal = glm::normalize(glm::vec3(
                cosine * ring.normalRadius,
                ring.normalY,
                sine * ring.normalRadius
            ));
            mesh.vertices.push_back({
                glm::vec3(cosine * ring.radius, ring.y, sine * ring.radius),
                normal,
                glm::vec2(
                    static_cast<float>(segment) / static_cast<float>(radialSegments),
                    static_cast<float>(ringIndex) / static_cast<float>(rings.size() - 1)
                ),
                glm::vec4(0.18f, 0.38f, 0.82f, 1.0f)
            });
        }
    }

    for (std::size_t ringIndex = 0; ringIndex + 1 < rings.size(); ++ringIndex) {
        for (std::uint32_t segment = 0; segment < radialSegments; ++segment) {
            const std::uint32_t nextSegment = (segment + 1) % radialSegments;
            const std::uint32_t first = static_cast<std::uint32_t>(
                ringIndex * radialSegments + segment
            );
            const std::uint32_t firstNext = static_cast<std::uint32_t>(
                ringIndex * radialSegments + nextSegment
            );
            const std::uint32_t second = static_cast<std::uint32_t>(
                (ringIndex + 1) * radialSegments + segment
            );
            const std::uint32_t secondNext = static_cast<std::uint32_t>(
                (ringIndex + 1) * radialSegments + nextSegment
            );
            mesh.indices.insert(mesh.indices.end(), {
                first, firstNext, second,
                second, firstNext, secondNext
            });
        }
    }
    return mesh;
}

void PlayerController::clear() {
    active_ = false;
    clickToMove_ = false;
    moveSpeedMultiplier_ = PlayerSettings::kDefaultMoveSpeedMultiplier;
    cameraFollowDistance_.reset();
    followElevation_.reset();
    cameraHeight_.reset();
    followCameraPose_.reset();
    cancelMove();
    debugModeEnabled_ = false;
    grounded_ = true;
    moving_ = false;
    jumpWasDown_ = false;
    dashWasDown_ = false;
    dashing_ = dashStarted_ = false;
    dashAnimationTimeSeconds_ = 0.0f;
    skillWasDown_.fill(false);
    basicAttackClipSeconds_ = 0;
    activeSkill_ = PlayerSkill::None;
    triggeredSkill_ = PlayerSkill::None;
    aerialUltimate_ = false;
    skillAnimationSeconds_ = kDefaultSkillAnimationSeconds;
    attackAnimationTimeSeconds_ = 0.0f;
    lookWasDown_ = false;
    lookDragging_ = false;
    spawnPosition_ = glm::vec3(0.0f);
    position_ = glm::vec3(0.0f);
    velocity_ = glm::vec3(0.0f);
    facingYawRadians_ = 0.0f;
    runAnimationTimeSeconds_ = 0.0f;
    runCycleDurationSeconds_ = kFallbackRunCycleSeconds;
    runGroundSpeed_ = PlayerSettings::kBotwLinkHeight * kFallbackRunStrideHeightRatio /
        kFallbackRunCycleSeconds;
    footTractionSamples_.assign(1, 1.0f);
}

void PlayerController::reset(
    const TerrainScene& terrain,
    PhysicsWorld& physics,
    const std::optional<glm::vec3>& spawnPosition,
    bool clickToMove
) {
    if (runCycleDurationSeconds_ <= 0.0f || runGroundSpeed_ <= 0.0f) {
        configureRunGait(
            kFallbackRunCycleSeconds,
            PlayerSettings::kBotwLinkHeight * kFallbackRunStrideHeightRatio /
                kFallbackRunCycleSeconds,
            {1.0f}
        );
    }
    spawnPosition_ = terrain.centerPosition();
    if (spawnPosition.has_value()) {
        spawnPosition_.x = spawnPosition->x;
        spawnPosition_.z = spawnPosition->z;
    }
    const std::optional<float> groundHeight = playerGroundHeight(
        terrain,
        glm::vec2(spawnPosition_.x, spawnPosition_.z)
    );
    if (groundHeight.has_value()) {
        spawnPosition_.y = *groundHeight;
    }
    physics.createPlayer(spawnPosition_, PlayerSettings::kBotwLinkHeight, PlayerSettings::kBotwLinkRadius, !clickToMove);
    position_ = physics.playerFootPosition();
    velocity_ = physics.playerLinearVelocity();
    grounded_ = physics.playerGrounded();
    moving_ = false;
    jumpWasDown_ = false;
    dashWasDown_ = false;
    dashing_ = dashStarted_ = false;
    dashAnimationTimeSeconds_ = 0.0f;
    skillWasDown_.fill(false);
    activeSkill_ = PlayerSkill::None;
    triggeredSkill_ = PlayerSkill::None;
    attackAnimationTimeSeconds_ = 0.0f;
    lookWasDown_ = false;
    lookDragging_ = false;
    followCameraPose_.reset();
    // Imported player models use local +Z as forward. Spawn facing world -Z.
    facingYawRadians_ = kPi;
    runAnimationTimeSeconds_ = 0.0f;
    yawRadians_ = 0.0f;
    clickToMove_ = clickToMove;
    cancelMove();
    cameraElevationRadians_ = cameraFollowDistance_ ? followElevation_.value_or(kFollowCameraElevation) :
        (clickToMove_ ? kClickToMoveCameraElevation : kInitialCameraElevation);
    debugModeEnabled_ = false;
    active_ = true;
}

bool PlayerController::teleport(
    const TerrainScene& terrain,
    PhysicsWorld& physics,
    const glm::vec2& worldPosition
) {
    if (!active_ || !std::isfinite(worldPosition.x) ||
        !std::isfinite(worldPosition.y)) {
        return false;
    }
    const std::optional<float> groundHeight = playerGroundHeight(
        terrain,
        worldPosition
    );
    if (!groundHeight.has_value()) {
        return false;
    }

    physics.createPlayer(
        glm::vec3(worldPosition.x, *groundHeight, worldPosition.y),
        PlayerSettings::kBotwLinkHeight,
        PlayerSettings::kBotwLinkRadius,
        !clickToMove_
    );
    cancelMove();
    physics.setPlayerFootTraction(glm::vec2(0.0f), 0.0f, 1.0f);
    position_ = physics.playerFootPosition();
    velocity_ = physics.playerLinearVelocity();
    grounded_ = physics.playerGrounded();
    moving_ = false;
    dashing_ = dashStarted_ = false;
    dashAnimationTimeSeconds_ = 0.0f;
    activeSkill_ = PlayerSkill::None;
    triggeredSkill_ = PlayerSkill::None;
    attackAnimationTimeSeconds_ = 0.0f;
    runAnimationTimeSeconds_ = 0.0f;
    lookDragging_ = false;
    followCameraPose_.reset();
    return true;
}

bool PlayerController::moveSpawn(const TerrainScene& terrain, PhysicsWorld& physics, const glm::vec2& worldPosition) {
    const bool wasDragging = lookDragging_;
    if (!teleport(terrain, physics, worldPosition)) return false;
    lookDragging_ = wasDragging;
    spawnPosition_ = position_;
    return true;
}

void PlayerController::setMoveSpeedMultiplier(float multiplier) {
    if (std::isfinite(multiplier)) {
        moveSpeedMultiplier_ = std::clamp(multiplier, PlayerSettings::kMinMoveSpeedMultiplier, PlayerSettings::kMaxMoveSpeedMultiplier);
    }
}

void PlayerController::setCameraFollowDistance(float distance) {
    if (std::isfinite(distance)) {
        if (!cameraFollowDistance_) cameraElevationRadians_ = followElevation_.value_or(kFollowCameraElevation);
        cameraFollowDistance_ = std::clamp(distance, PlayerSettings::kMinCameraFollowDistance, PlayerSettings::kMaxCameraFollowDistance);
    }
}

float PlayerController::cameraHeight() const {
    return cameraHeight_.value_or(cameraFollowDistance_ ? kDefaultFollowCameraHeight : kDefaultOrbitCameraHeight);
}

void PlayerController::setFollowCameraAngles(float elevation, float yaw) {
    if (!std::isfinite(elevation) || !std::isfinite(yaw)) return;
    yawRadians_ = std::remainder(yaw, 2.0f * kPi);
    followElevation_ = std::clamp(elevation, kMinCameraElevation, kMaxCameraElevation);
    cameraElevationRadians_ = *followElevation_;
    followCameraPose_.reset();
}

void PlayerController::setCameraHeight(float height) {
    if (std::isfinite(height)) {
        cameraHeight_ = std::clamp(height, PlayerSettings::kMinCameraHeight, PlayerSettings::kMaxCameraHeight);
    }
}

void PlayerController::recenterFollowCamera() {
    if (!cameraFollowDistance_) return;
    // Capture the current heading once. Later turns belong to the character alone.
    yawRadians_ = std::remainder(kPi - facingYawRadians_, 2.0f * kPi);
    cameraElevationRadians_ = followElevation_.value_or(kFollowCameraElevation);
    lookDragging_ = false;
}

void PlayerController::configureRunGait(
    float cycleDurationSeconds,
    float groundSpeed,
    std::vector<float> footTractionSamples
) {
    if (!std::isfinite(cycleDurationSeconds) || cycleDurationSeconds <= 0.0f ||
        !std::isfinite(groundSpeed) || groundSpeed <= 0.0f) {
        return;
    }
    runCycleDurationSeconds_ = cycleDurationSeconds;
    runGroundSpeed_ = groundSpeed;
    footTractionSamples_ = std::move(footTractionSamples);
    if (footTractionSamples_.empty()) {
        footTractionSamples_.assign(1, 1.0f);
    }
    for (float& traction : footTractionSamples_) {
        traction = std::isfinite(traction)
            ? std::clamp(traction, 0.0f, 1.0f)
            : 1.0f;
    }
    runAnimationTimeSeconds_ = 0.0f;
}

void PlayerController::configureSkillAnimation(PlayerSkill skill, float durationSeconds) {
    if (skill != PlayerSkill::None && std::isfinite(durationSeconds) && durationSeconds > 0.0f) {
        skillAnimationSeconds_[static_cast<std::size_t>(skill)] = durationSeconds;
    }
}

void PlayerController::configureBasicAttack(float clipSeconds) {
    basicAttackClipSeconds_ = std::isfinite(clipSeconds) && clipSeconds > 0 ? clipSeconds : 0;
}

void PlayerController::cancelMove() {
    if (attackTarget_ && !dashing_ && activeSkill_ == PlayerSkill::E) activeSkill_ = PlayerSkill::None;
    moveDestination_.reset();
    attackTarget_.reset();
    basicAttackStarted_ = basicAttacking_ = false;
}

void PlayerController::setMoveDestination(const glm::vec2& destination) {
    cancelMove();
    moveDestination_ = destination;
}

bool PlayerController::setAttackTarget(std::uint32_t id) {
    if (!active_ || !clickToMove_ || debugModeEnabled_ || basicAttackClipSeconds_ <= 0) return false;
    if (attackTarget_ != id) {
        moveDestination_.reset();
        basicAttackStarted_ = basicAttacking_ = false;
        attackTarget_ = id;
    }
    return true;
}

bool PlayerController::beginBasicAttack() {
    if (!active_ || !grounded_ || attacking() || dashing_ || debugModeEnabled_ || basicAttackClipSeconds_ <= 0)
        return false;
    moveDestination_.reset();
    moving_ = false;
    basicAttackStarted_ = basicAttacking_ = true;
    attackAnimationTimeSeconds_ = 0;
    return true;
}

void PlayerController::turnToward(glm::vec2 direction, float maximumTurn) {
    const float targetYaw = std::atan2(direction.x, direction.y);
    const float delta = std::remainder(targetYaw - facingYawRadians_, 2.0f * kPi);
    facingYawRadians_ = std::remainder(facingYawRadians_ +
        std::clamp(delta, -maximumTurn, maximumTurn), 2.0f * kPi);
}

std::optional<glm::vec2> PlayerController::updateAttackTarget(const PhysicsWorld& physics, float deltaSeconds) {
    if (!attackTarget_ || dashing_ ||
        (activeSkill_ != PlayerSkill::None && activeSkill_ != PlayerSkill::E)) return {};
    const auto target = physics.characterTarget(*attackTarget_);
    if (!target || debugModeEnabled_) {
        cancelMove();
        return {};
    }
    const auto offset = target->foot - physics.playerFootPosition();
    const glm::vec2 direction(offset.x, offset.z);
    const float distance = glm::length(direction);
    if (activeSkill_ == PlayerSkill::E) {
        // Ease into the turn while the feet settle, before running or swinging.
        const float t = (attackAnimationTimeSeconds_ - kDashDurationSeconds) / kDashRecoverySeconds;
        if (distance > 0.001f) turnToward(direction, kAttackTurnSpeed * glm::smoothstep(0.f, 1.f, t) * deltaSeconds);
        return {};
    }
    const float reach = PlayerSettings::kBotwLinkRadius + target->radius + kSwordReach;
    // Allow pursuit during recovery, with a little slack at the edge of reach.
    const bool recovering = attackAnimationTimeSeconds_ >= basicAttackClipSeconds_ * 0.4f;
    if (distance > reach && (!basicAttacking_ || (recovering && distance > reach + 0.15f))) {
        basicAttacking_ = false;
        return glm::vec2(target->foot.x, target->foot.z);
    }
    if (distance > 0.001f) turnToward(direction, kAttackTurnSpeed * deltaSeconds);
    if (!basicAttacking_ && std::abs(offset.y) <= 2.0f) beginBasicAttack();
    return {};
}

float PlayerController::airStrikePhase() const {
    return airStriking() ? attackAnimationTimeSeconds_ /
        skillAnimationSeconds_[static_cast<std::size_t>(PlayerSkill::R)] : 0.0f;
}

float PlayerController::currentFootTraction() const {
    if (footTractionSamples_.empty() || runCycleDurationSeconds_ <= 0.0f) {
        return 1.0f;
    }
    const float phase = std::clamp(
        runAnimationTimeSeconds_ / runCycleDurationSeconds_,
        0.0f,
        1.0f
    );
    const float samplePosition = phase *
        static_cast<float>(footTractionSamples_.size());
    const std::size_t leftIndex = static_cast<std::size_t>(samplePosition) %
        footTractionSamples_.size();
    const std::size_t rightIndex = (leftIndex + 1) % footTractionSamples_.size();
    const float factor = samplePosition - std::floor(samplePosition);
    return glm::mix(
        footTractionSamples_[leftIndex],
        footTractionSamples_[rightIndex],
        factor
    );
}

glm::vec3 PlayerController::horizontalForward() const {
    return glm::normalize(glm::vec3(
        std::sin(yawRadians_),
        0.0f,
        -std::cos(yawRadians_)
    ));
}

void PlayerController::update(
    Window* window,
    float deltaSeconds,
    PhysicsWorld& physics,
    bool keyboardCaptured,
    bool mouseCaptured,
    const GamepadInput& gamepad,
    const std::array<bool, kPlayerSkillCount>& skillEnabled,
    std::optional<std::uint32_t> dashTarget,
    float movementFactor
) {
    if (!active_) {
        return;
    }
    deltaSeconds = std::clamp(deltaSeconds, 0.0f, 0.1f);
    grounded_ = physics.playerGrounded();
    dashStarted_ = false;
    basicAttackStarted_ = false;
    dashing_ = physics.playerDashing();
    triggeredSkill_ = PlayerSkill::None;
    constexpr std::array skillKeys{Key::SkillQ, Key::SkillW, Key::SkillE, Key::SkillR};
    static_assert(skillKeys.size() == kPlayerSkillCount);
    for (std::size_t index = 0; index < skillKeys.size(); ++index) {
        const bool down = keyPressed(window, skillKeys[index]) || gamepad.pressed(skillKeys[index]);
        if (!dashing_ && !airStriking() && !keyboardCaptured && skillEnabled[index] && down && !skillWasDown_[index] &&
            triggeredSkill_ == PlayerSkill::None) {
            triggeredSkill_ = static_cast<PlayerSkill>(index);
        }
        skillWasDown_[index] = down;
    }
    if (triggeredSkill_ == PlayerSkill::R && aerialUltimate_) {
        const auto direction = debugModeEnabled_ ? std::nullopt :
            physics.startAirStrike(skillAnimationSeconds_[static_cast<std::size_t>(PlayerSkill::R)]);
        if (direction) {
            facingYawRadians_ = std::atan2(direction->x, direction->y);
            cancelMove();
        } else {
            triggeredSkill_ = PlayerSkill::None;
        }
    }
    const auto beginDash = [&](glm::vec2 direction) {
        dashDirection_ = direction;
        dashAnimationTimeSeconds_ = 0.0f;
        dashStarted_ = dashing_ = true;
        facingYawRadians_ = std::atan2(direction.x, direction.y);
        activeSkill_ = PlayerSkill::None;
        cancelMove();
    };
    float swingRemainder = 0;
    if (triggeredSkill_ == PlayerSkill::E && dashTarget) {
        if (const auto direction = physics.startDashThrough(*dashTarget, kDashDurationSeconds)) {
            beginDash(*direction);
            setAttackTarget(*dashTarget);
            // Keep the attack clock in sync with the lunge through the last physics step.
            activeSkill_ = PlayerSkill::E;
            attackAnimationTimeSeconds_ = deltaSeconds;
        } else {
            triggeredSkill_ = PlayerSkill::None;
        }
    } else if (triggeredSkill_ != PlayerSkill::None) {
        basicAttacking_ = false;
        activeSkill_ = triggeredSkill_;
        attackAnimationTimeSeconds_ = 0.0f;
    } else if (attacking()) {
        const float duration = basicAttacking() ? basicAttackClipSeconds_
            : activeSkill_ == PlayerSkill::E && attackTarget_ ? kDashDurationSeconds + kDashRecoverySeconds
            : skillAnimationSeconds_[static_cast<std::size_t>(activeSkill_)];
        // Sample the entire swing, including recovery, at the combat cadence.
        const float rate = basicAttacking() ? std::max(1.f, duration / kBasicAttackPeriod) : 1.f;
        attackAnimationTimeSeconds_ += deltaSeconds * rate;
        if (!dashing_ && attackAnimationTimeSeconds_ >= duration) {
            if (basicAttacking_) swingRemainder = attackAnimationTimeSeconds_ - duration;
            basicAttacking_ = false;
            activeSkill_ = PlayerSkill::None;
        }
    }

    bool orbitChanged = false;
    const auto orbitCamera = [&](float yawDelta, float pitchUp) {
        if (yawDelta == 0.0f && pitchUp == 0.0f) return;
        if (!orbitChanged && followCameraPose_) {
            // Manual input can interrupt a smooth recenter at the displayed angle.
            yawRadians_ = kPi - followCameraPose_->yaw;
            cameraElevationRadians_ = followCameraPose_->elevation;
        }
        orbitChanged = true;
        yawRadians_ = std::remainder(yawRadians_ + yawDelta, 2.0f * kPi);
        cameraElevationRadians_ = std::clamp(cameraElevationRadians_ - pitchUp,
            kMinCameraElevation, kMaxCameraElevation);
    };
    const bool lookDown = lookPressed(window);
    if (!lookDown) {
        lookDragging_ = false;
    } else if (!lookWasDown_) {
        lookDragging_ = !mouseCaptured;
        if (lookDragging_) {
            cursorPosition(window, &lastCursorX_, &lastCursorY_);
        }
    } else if (lookDragging_) {
        double cursorX = 0.0;
        double cursorY = 0.0;
        cursorPosition(window, &cursorX, &cursorY);
        orbitCamera(static_cast<float>(lastCursorX_ - cursorX) * kMouseSensitivity,
            static_cast<float>(lastCursorY_ - cursorY) * kMouseSensitivity);
        lastCursorX_ = cursorX;
        lastCursorY_ = cursorY;
    }
    lookWasDown_ = lookDown;
    const bool stickLooking = !keyboardCaptured && (gamepad.lookRight != 0.0f || gamepad.lookUp != 0.0f);
    if (stickLooking) {
        orbitCamera(gamepad.lookRight * kGamepadLookSpeed * deltaSeconds,
            gamepad.lookUp * kGamepadLookSpeed * deltaSeconds);
    }

    const bool dashDown = keyPressed(window, Key::Dash);
    const bool wantsDash = !airStriking() && !debugModeEnabled_ && !keyboardCaptured && dashDown && !dashWasDown_;
    dashWasDown_ = dashDown;
    const bool jumpDown = keyPressed(window, Key::Jump) || gamepad.pressed(Key::Jump);

    glm::vec2 movementDirection2D(0.0f);
    float movementStrength = 1.0f;
    const bool stickMoving = !keyboardCaptured && gamepad.moving();
    float destinationDistance = 0.0f;
    bool arrived = false;
    std::optional<glm::vec2> activeDestination;
    if (clickToMove_ && !stickMoving) {
        if (!keyboardCaptured && !wantsDash && attackTarget_) {
            activeDestination = updateAttackTarget(physics, deltaSeconds);
            // Carry fractional frames into the next swing instead of losing time every cycle.
            if (basicAttackStarted_) attackAnimationTimeSeconds_ = swingRemainder;
        } else if ((!attacking() || wantsDash) && !keyboardCaptured) {
            activeDestination = moveDestination_;
        }
        if (activeDestination) {
            const glm::vec3 position = physics.playerFootPosition();
            const glm::vec2 offset = *activeDestination - glm::vec2(position.x, position.z);
            destinationDistance = glm::length(offset);
            arrived = destinationDistance <= PhysicsWorld::kPlayerArrivalRadius;
            if (!arrived) movementDirection2D = offset / destinationDistance;
        }
    } else if ((!attacking() || wantsDash) && !keyboardCaptured && window != nullptr) {
        MovementInput input = gamepad.movement;
        if (stickMoving) {
            movementStrength = std::min(1.0f, std::hypot(input.right, input.forward));
        } else {
            const bool moveLeft = keyPressed(window, Key::A) || keyPressed(window, Key::Left);
            const bool moveRight = keyPressed(window, Key::D) || keyPressed(window, Key::Right);
            const bool moveForward =
                (!skillEnabled[static_cast<std::size_t>(PlayerSkill::W)] && keyPressed(window, Key::W)) ||
                keyPressed(window, Key::Up);
            const bool moveBackward = keyPressed(window, Key::S) || keyPressed(window, Key::Down);
            input = analogMovement(window);
            input.right += static_cast<float>(moveRight) - static_cast<float>(moveLeft);
            input.forward += static_cast<float>(moveForward) - static_cast<float>(moveBackward);
        }
        const glm::vec3 forward = horizontalForward();
        const glm::vec3 right = glm::vec3(-forward.z, 0.0f, forward.x);
        const glm::vec3 inputDirection = forward * input.forward + right * input.right;
        if (glm::length(inputDirection) > 0.001f) {
            movementDirection2D = glm::normalize(glm::vec2(inputDirection.x, inputDirection.z));
        }
    }
    if (wantsDash && grounded_ && !dashing_) {
        const glm::vec3 facing = forwardFromYaw(facingYawRadians_);
        const glm::vec2 direction = movementDirection2D != glm::vec2(0.0f)
            ? movementDirection2D : glm::vec2(facing.x, facing.z);
        const float speed = kDashDistance / kDashDurationSeconds;
        if (physics.startPlayerDash(direction * speed, kDashDurationSeconds)) {
            beginDash(direction);
            triggeredSkill_ = PlayerSkill::None;
        }
    }
    if (dashing_) {
        movementDirection2D = dashDirection_;
        activeDestination.reset();
        dashAnimationTimeSeconds_ = std::min(kDashDurationSeconds, dashAnimationTimeSeconds_ + deltaSeconds);
    }
    if (!airStriking() && !debugModeEnabled_ && !keyboardCaptured && jumpDown && !jumpWasDown_ && grounded_ &&
        physics.jump(kJumpSpeed)) {
        grounded_ = false;
    }
    jumpWasDown_ = jumpDown;

    moving_ = movementDirection2D != glm::vec2(0.0f);
    if (moving_) {
        turnToward(movementDirection2D, (attackTarget_ ? kAttackTurnSpeed : kPlayerTurnSpeed) * deltaSeconds);
    }
    const bool sprinting = moving_ && !dashing_ && !keyboardCaptured &&
        (keyPressed(window, Key::LeftShift) || keyPressed(window, Key::RightShift));
    const float speedMultiplier = moveSpeedMultiplier_ * movementStrength * movementFactor *
        (sprinting ? kSprintSpeedMultiplier : 1.0f) *
        (activeDestination ? kClickToMoveSpeedMultiplier : 1.0f) *
        (debugModeEnabled_ ? kDebugMovementSpeedMultiplier : 1.0f);
    const float targetSpeed = runGroundSpeed_ * speedMultiplier;
    if (moving_ && runCycleDurationSeconds_ > 0.0f) {
        runAnimationTimeSeconds_ = std::fmod(
            runAnimationTimeSeconds_ + deltaSeconds * speedMultiplier,
            runCycleDurationSeconds_
        );
    } else {
        runAnimationTimeSeconds_ = 0.0f;
    }
    if (debugModeEnabled_) {
        float speed = targetSpeed;
        if (activeDestination) speed = std::min(speed, destinationDistance * PhysicsWorld::kPlayerDestinationSlowdownRate);
        physics.setPlayerDebugMovement(
            movementDirection2D * speed,
            !keyboardCaptured && jumpDown ? kDebugAscentSpeed : 0.0f
        );
    } else if (dashing_) {
        physics.setPlayerFootTraction(glm::vec2(0.0f), 0.0f, 1.0f);
    } else {
        physics.setPlayerFootTraction(
            movementDirection2D,
            moving_ || activeDestination ? targetSpeed : 0.0f,
            moving_ ? currentFootTraction() : 1.0f,
            activeDestination
        );
    }
    physics.simulate(deltaSeconds);
    const bool finishingE = dashing_ && activeSkill_ == PlayerSkill::E;
    dashing_ = physics.playerDashing();
    if (moveDestination_ && activeDestination && (debugModeEnabled_ ? arrived : physics.playerReachedMoveDestination())) {
        cancelMove();
        moving_ = false;
    }
    position_ = physics.playerRenderFootPosition();
    velocity_ = physics.playerLinearVelocity();
    grounded_ = physics.playerGrounded();
    if (finishingE && !dashing_) {
        // Continue the same clip from the final dash pose. A ground order skips recovery.
        attackAnimationTimeSeconds_ = kDashDurationSeconds;
        if (!attackTarget_) activeSkill_ = PlayerSkill::None;
        moving_ = !keyboardCaptured && moveDestination_.has_value();
    }
    if (cameraFollowDistance_) updateFollowCamera(physics, deltaSeconds, orbitChanged);
}

PlayerController::FollowCameraPose PlayerController::desiredFollowCameraPose() const {
    return {kPi - yawRadians_, cameraElevationRadians_, *cameraFollowDistance_};
}

float PlayerController::followCameraClearance(const PhysicsWorld& physics, float yaw, float distance) const {
    return physics.terrainSweepDistance(
        position_ + glm::vec3(0.0f, cameraHeight(), 0.0f), -forwardFromYaw(yaw), distance, kCameraCollisionRadius
    );
}

void PlayerController::updateFollowCamera(const PhysicsWorld& physics, float deltaSeconds, bool orbitInputActive) {
    const auto desired = desiredFollowCameraPose();
    if (!followCameraPose_) {
        followCameraPose_ = desired;
        followCameraPose_->distance = followCameraClearance(physics, desired.yaw, desired.distance);
        return;
    }

    auto& pose = *followCameraPose_;
    if (orbitInputActive) {
        // Direct orbit input stays responsive.
        pose.yaw = desired.yaw;
        pose.elevation = desired.elevation;
    } else {
        // Follow changes in the desired view along the shortest arc, including
        // when a manual orbit is recentered.
        const float blend = -std::expm1(-kFollowCameraTurnResponse * deltaSeconds);
        const float maxStep = kFollowCameraTurnSpeed * deltaSeconds;
        const float yawDifference = std::remainder(desired.yaw - pose.yaw, 2.0f * kPi);
        glm::vec2 step = glm::vec2(yawDifference, desired.elevation - pose.elevation) * blend;
        const float stepLength = glm::length(step);
        if (stepLength > maxStep) step *= maxStep / stepLength;
        pose.yaw = std::remainder(pose.yaw + step.x, 2.0f * kPi);
        pose.elevation += step.y;
    }

    // Test the actual camera heading. Obstructions shorten the arm immediately.
    // Ease the distance back out once the space behind the player clears.
    const float sweepDistance = std::max(desired.distance, pose.distance);
    const float clearance = followCameraClearance(physics, pose.yaw, sweepDistance);
    const float armBlend = -std::expm1(-kFollowCameraArmResponse * deltaSeconds);
    pose.distance = std::min(clearance, std::lerp(pose.distance, std::min(desired.distance, clearance), armBlend));
}

PlayerCameraView PlayerController::cameraView(const PhysicsWorld& physics) const {
    const glm::vec3 pivot = position_ + glm::vec3(0.0f, cameraHeight(), 0.0f);
    if (cameraFollowDistance_) {
        auto pose = followCameraPose_.value_or(desiredFollowCameraPose());
        if (!followCameraPose_) pose.distance = followCameraClearance(physics, pose.yaw, pose.distance);
        const glm::vec3 forward = forwardFromYaw(pose.yaw);
        const glm::vec3 eye = pivot - forward * pose.distance;
        const glm::vec3 look = forward * std::cos(pose.elevation) -
            glm::vec3(0.0f, std::sin(pose.elevation), 0.0f);
        return {eye, eye + look};
    }

    const glm::vec3 orbitDirection =
        -horizontalForward() * std::cos(cameraElevationRadians_) +
        glm::vec3(0.0f, std::sin(cameraElevationRadians_), 0.0f);
    const float armLength = clickToMove_ ? kClickToMoveCameraDistance : kCameraDistance;
    const float distance = physics.terrainSweepDistance(
        pivot, orbitDirection, armLength, kCameraCollisionRadius
    );
    const glm::vec3 eye = pivot + orbitDirection * distance;
    // Keep the view direction valid even when terrain forces the eye to the pivot.
    return {eye, eye - orbitDirection * armLength};
}

} // namespace VulkCore
