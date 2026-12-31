#include "vulkcore/Gameplay/Player.hpp"
#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Platform/MovementInput.hpp"
#include "vulkcore/Terrain/Meadow.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

// Exercise the controller without a display or a physical keyboard.
struct GLFWwindow {
    std::array<bool, static_cast<unsigned>(VulkCore::Key::Count)> keys{};
    bool& operator[](VulkCore::Key key) { return keys[static_cast<unsigned>(key)]; }
};

namespace VulkCore {
bool keyPressed(Window* window, Key key) { return (*window)[key]; }
MovementInput analogMovement(Window*) { return {}; }
bool lookPressed(Window*) { return false; }
void cursorPosition(Window*, double*, double*) {}
}

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
bool near(float value, float expected) { return std::abs(value - expected) < 0.00001f; }

void checkPlayerControls() {
    using namespace VulkCore;
    const auto terrain = TerrainScene::generateMeadow({1729, 2.65f, 8.5f, 42, 2.4f});
    PhysicsWorld physics;
    physics.setTerrain(terrain->buildMesh());
    PlayerController player;
    player.reset(*terrain, physics, glm::vec3(0, 10, 9.5f));
    player.configureRunGait(1.0f, 2.0f, {1.0f});
    player.setMoveSpeedMultiplier(1.5f);
    Window input;
    const auto speed = [&](bool captured = false) {
        // Let the capsule accelerate against the same foot traction limit as the game.
        for (int i = 0; i < 60; ++i)
            player.update(&input, 1.0f / 60, physics, captured, false, {}, {});
        return std::hypot(player.velocity().x, player.velocity().z);
    };
    input[Key::LeftShift] = true;
    require(speed() < 0.1f && !player.moving(), "Shift alone moved the player");
    input[Key::W] = true;
    require(std::abs(speed() - 7.5f) < 0.25f, "Left Shift did not accelerate movement");
    input[Key::RightShift] = true;
    require(std::abs(speed() - 7.5f) < 0.25f, "Shift multipliers stacked");
    input[Key::LeftShift] = false;
    input[Key::D] = true;
    require(std::abs(speed() - 7.5f) < 0.25f, "Right Shift or diagonal speed was incorrect");
    input[Key::RightShift] = false;
    require(std::abs(speed() - 3.0f) < 0.25f && near(player.moveSpeedMultiplier(), 1.5f),
        "Releasing Shift did not restore the configured speed");
    input[Key::RightShift] = true;
    require(speed(true) < 0.1f && !player.moving(), "Captured keyboard moved the player");

    input = {};
    player.setMoveSpeedMultiplier(1);
    player.configureBasicAttack(1.66667f);
    player.configureSkillAnimation(PlayerSkill::E, 1.06667f);
    std::array<bool, kPlayerSkillCount> skills{};
    skills[static_cast<unsigned>(PlayerSkill::E)] = true;
    const auto tick = [&](int frames = 1) {
        for (int i = 0; i < frames; ++i)
            player.update(&input, 1.f / 60, physics, false, false, {}, skills, 10);
    };
    const auto spawn = [&] {
        player.reset(*terrain, physics, glm::vec3(0, 10, 9.5f), true);
        tick(30);
    };
    const auto enemy = [&](unsigned id, float x, float z) {
        physics.moveCharacterCapsule(id, {x, terrain->renderedHeightAtWorld({x, z}).value(), z}, 1.8f, 0.4f);
    };
    spawn();
    enemy(10, 0, 8.2f);
    require(player.setAttackTarget(10), "Attack order rejected");
    tick();
    require(player.basicAttackStarted() && !player.moving(), "In-range attack did not start immediately");
    int swings = 1;
    for (int i = 0; i < 100; ++i) {
        player.setAttackTarget(10);
        tick();
        require(player.basicAttacking(), "Idle frame between repeated swings");
        if (player.basicAttackStarted()) ++swings;
    }
    require(swings == 3, "Repeated clicks restarted or stalled the attack cycle");
    enemy(10, 5, 8.2f);
    tick(18);
    require(player.moving() && !player.attacking(), "Did not chase a retreating enemy");
    for (int i = 0; i < 120 && !player.basicAttacking(); ++i) tick();
    require(player.basicAttackStarted() && std::sin(player.facingYawRadians()) > 0.8f,
        "Failed to face and attack after closing the gap");
    player.setMoveDestination({0, 9.5f});
    tick();
    require(player.moving() && !player.attacking(), "Ground order did not interrupt the swing");
    tick(150);
    require(!player.attacking() && !player.moving(), "Attack resumed after a ground order");

    spawn();
    enemy(10, 0, 6.5f);
    input[Key::SkillE] = true;
    tick();
    require(player.dashStarted(), "Targeted E did not start");
    input[Key::SkillE] = false;
    tick(14);
    require(!player.dashing() && player.activeSkill() == PlayerSkill::E && !player.moving() &&
        near(player.attackAnimationTimeSeconds(), PlayerController::kDashDurationSeconds),
        "E did not continue from its final dash pose");
    tick(7);
    require(player.activeSkill() == PlayerSkill::E && !player.basicAttacking() &&
        player.attackAnimationTimeSeconds() > 0.36f, "E recovery ended early or froze");
    tick();
    require(player.activeSkill() == PlayerSkill::None && (player.moving() || player.basicAttacking()),
        "E recovery stalled the follow-up");
    for (int i = 0; i < 50 && !player.basicAttacking(); ++i) tick();
    require(player.basicAttackStarted() && std::cos(player.facingYawRadians()) > 0.9f,
        "E did not turn back and attack its target");
    physics.removeCharacterCapsule(10);
    tick();
    require(!player.attacking() && !player.moving(), "Removed enemy kept the attack alive");

    spawn();
    enemy(10, 0, 6.5f);
    input[Key::SkillE] = true;
    tick();
    input[Key::SkillE] = false;
    require(player.dashing(), "Second E did not start");
    player.setMoveDestination({4, 3.5f});
    tick(80);
    require(!player.attacking() && player.position().x > 2, "E overrode a newer ground order");

    physics.removeCharacterCapsule(10);
    spawn();
    enemy(10, 0, 6.5f);
    enemy(11, 1.3f, 3.6f);
    input[Key::SkillE] = true;
    tick();
    input[Key::SkillE] = false;
    require(player.dashing() && player.setAttackTarget(11), "Could not retarget during E");
    // Uneven frame times straddle the last fixed dash step and successive attack periods.
    float elapsed = 0;
    float recovery = 0;
    bool landed = false;
    swings = 0;
    for (int i = 0; i < 100; ++i) {
        const float dt = i % 2 ? 0.025f : 0.06f;
        player.update(&input, dt, physics, false, false, {}, skills, 10);
        if (player.dashing()) continue;
        if (landed) recovery += dt;
        landed = true;
        if (player.activeSkill() == PlayerSkill::E) {
            require(recovery < 0.13f && !player.basicAttacking(), "E held too long on slow frames");
            continue;
        }
        require(recovery >= 0.13f, "Attack skipped E recovery on slow frames");
        require(player.basicAttacking(), "Lost the new target at the end of E");
        if (swings) elapsed += dt;
        if (player.basicAttackStarted()) {
            require(std::abs(elapsed - swings * 0.75f) < 0.061f, "Attack rhythm drifted on slow frames");
            ++swings;
        }
    }
    require(swings >= 5 && std::sin(player.facingYawRadians()) > 0.9f, "E restored the old target");
}
}

int main() {
    try {
        const auto stopped = VulkCore::clampMovementInput(0, 0);
        require(stopped.right == 0 && stopped.forward == 0, "Centered joystick moved the player");
        const auto partial = VulkCore::clampMovementInput(0.3, 0.7);
        require(near(partial.right, 0.3f) && near(partial.forward, 0.7f), "Continuous direction snapped to a key axis");
        const auto outside = VulkCore::clampMovementInput(3, 4);
        require(near(outside.right, 0.6f) && near(outside.forward, 0.8f), "Clamping changed the joystick angle");
        require(near(std::hypot(outside.right, outside.forward), 1), "Joystick input exceeded its movement radius");
        const auto backwardLeft = VulkCore::clampMovementInput(-3, -4);
        require(near(backwardLeft.right, -0.6f) && near(backwardLeft.forward, -0.8f), "Negative directions were reversed");
        for (const double invalid : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
            const auto invalidRight = VulkCore::clampMovementInput(invalid, 1);
            const auto invalidForward = VulkCore::clampMovementInput(1, invalid);
            require(invalidRight.right == 0 && invalidRight.forward == 0 &&
                invalidForward.right == 0 && invalidForward.forward == 0, "Invalid input reached player movement");
        }
        const auto drift = VulkCore::gamepadStickInput(0.12, -0.12);
        require(drift.right == 0 && drift.forward == 0, "Gamepad stick drift passed the dead zone");
        const auto diagonal = VulkCore::gamepadStickInput(0.15, -0.15);
        require(diagonal.right > 0 && near(diagonal.right, -diagonal.forward), "Dead zone was not radial");
        const auto halfTilt = VulkCore::gamepadStickInput(0, 0.6);
        require(halfTilt.right == 0 && near(halfTilt.forward, 0.5f), "Gamepad stick did not scale beyond the dead zone");
        const auto fullTilt = VulkCore::gamepadStickInput(-1, 1);
        require(fullTilt.right < 0 && fullTilt.forward > 0 &&
            near(std::hypot(fullTilt.right, fullTilt.forward), 1), "Full diagonal gamepad tilt exceeded unit speed");
        checkPlayerControls();
        std::cout << "Movement, sprint and attack checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
