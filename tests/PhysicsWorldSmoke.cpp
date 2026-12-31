#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

#include <cmath>
#include <iostream>

namespace {

VulkCore::TerrainMeshData makeGroundPlane() {
    VulkCore::TerrainMeshData mesh;
    mesh.vertices = {
        {glm::vec3(-10.0f, 0.0f, -10.0f)},
        {glm::vec3(-10.0f, 0.0f, 10.0f)},
        {glm::vec3(0.0f, 0.0f, -10.0f)},
        {glm::vec3(0.0f, 0.0f, 10.0f)},
        {glm::vec3(0.0f, 0.0f, -10.0f)},
        {glm::vec3(0.0f, 0.0f, 10.0f)},
        {glm::vec3(10.0f, 2.0f, -10.0f)},
        {glm::vec3(10.0f, 2.0f, 10.0f)}
    };
    mesh.indices = {
        0, 1, 2, 2, 1, 3,
        4, 5, 6, 6, 5, 7
    };
    VulkCore::TerrainChunkMesh leftChunk;
    leftChunk.indexOffset = 0;
    leftChunk.indexCount = 6;
    leftChunk.boundsMinimum = glm::vec3(-10.0f, 0.0f, -10.0f);
    leftChunk.boundsMaximum = glm::vec3(0.0f, 0.0f, 10.0f);
    VulkCore::TerrainChunkMesh rightChunk;
    rightChunk.indexOffset = 6;
    rightChunk.indexCount = 6;
    rightChunk.boundsMinimum = glm::vec3(0.0f, 0.0f, -10.0f);
    rightChunk.boundsMaximum = glm::vec3(10.0f, 2.0f, 10.0f);
    mesh.chunks = {leftChunk, rightChunk};
    return mesh;
}

} // namespace

int main() {
    VulkCore::PhysicsWorld physics;
    physics.setTerrain(makeGroundPlane());
    physics.createPlayer(glm::vec3(-2.0f, 2.0f, 0.0f), 1.58f, 0.27f);

    for (int step = 0; step < 180; ++step) {
        physics.simulate(1.0f / 60.0f);
    }

    const glm::vec3 restingPosition = physics.playerFootPosition();
    if (!physics.playerGrounded() || std::abs(restingPosition.y) > 0.08f) {
        std::cerr << "player did not settle on the terrain: y="
                  << restingPosition.y << '\n';
        return 1;
    }

    // The camera sweep should stop before its center reaches the rising slope.
    constexpr float kCameraSweepDistance = 5.0f;
    constexpr float kCameraRadius = 0.25f;
    const float slopeDistance = physics.terrainSweepDistance(
        glm::vec3(0.0f, 0.92f, 0.0f),
        glm::vec3(1.0f, 0.0f, 0.0f),
        kCameraSweepDistance,
        kCameraRadius
    );
    const float unobstructedDistance = physics.terrainSweepDistance(
        restingPosition + glm::vec3(0.0f, 0.92f, 0.0f),
        glm::vec3(-1.0f, 0.0f, 0.0f),
        kCameraSweepDistance,
        kCameraRadius
    );
    const float initialOverlapDistance = physics.terrainSweepDistance(
        glm::vec3(-2.0f, 0.125f, 0.0f),
        glm::vec3(-1.0f, 0.0f, 0.0f),
        kCameraSweepDistance,
        kCameraRadius
    );
    if (std::abs(slopeDistance - 3.325f) > 0.02f ||
        unobstructedDistance != kCameraSweepDistance || initialOverlapDistance != 0.0f) {
        std::cerr << "unexpected camera clearance: slope=" << slopeDistance
                  << ", clear=" << unobstructedDistance
                  << ", overlap=" << initialOverlapDistance << '\n';
        return 8;
    }

    physics.setPlayerFootTraction(glm::vec2(1.0f, 0.0f), 2.0f, 1.0f);
    physics.simulate(1.0f / 60.0f);
    const float firstTractionStepSpeed = physics.playerLinearVelocity().x;
    if (firstTractionStepSpeed <= 0.0f || firstTractionStepSpeed >= 2.0f) {
        std::cerr << "foot traction did not accelerate progressively: vx="
                  << firstTractionStepSpeed << '\n';
        return 2;
    }
    for (int step = 1; step < 180; ++step) {
        physics.simulate(1.0f / 60.0f);
    }
    physics.setPlayerFootTraction(glm::vec2(0.0f), 0.0f, 1.0f);
    if (!physics.playerGrounded() || physics.playerFootPosition().x < 2.0f) {
        std::cerr << "player did not cross the terrain chunk boundary: x="
                  << physics.playerFootPosition().x << '\n';
        return 3;
    }
    for (int step = 0; step < 60; ++step) {
        physics.simulate(1.0f / 60.0f);
    }
    if (std::abs(physics.playerLinearVelocity().x) > 0.1f) {
        std::cerr << "static foot friction did not stop the player: vx="
                  << physics.playerLinearVelocity().x << '\n';
        return 4;
    }

    const glm::vec3 preJumpPosition = physics.playerFootPosition();
    if (!physics.jump(6.2f)) {
        std::cerr << "grounded player could not jump\n";
        return 5;
    }
    physics.simulate(1.0f / 60.0f);
    const glm::vec3 postJumpPosition = physics.playerFootPosition();
    if (postJumpPosition.y <= preJumpPosition.y) {
        std::cerr << "jump did not move the player upward\n";
        return 6;
    }

    physics.simulate(1.0f / 120.0f);
    const glm::vec3 renderPosition = physics.playerRenderFootPosition();
    if (renderPosition.y <= preJumpPosition.y ||
        renderPosition.y >= postJumpPosition.y) {
        std::cerr << "render pose was not interpolated between fixed steps: y="
                  << renderPosition.y << '\n';
        return 7;
    }

    physics.createPlayer(glm::vec3(-8.0f, 0.025f, 0.0f), 1.58f, 0.27f);
    const glm::vec3 debugStart = physics.playerFootPosition();
    physics.setPlayerDebugMovement(glm::vec2(8.0f, 0.0f), 6.0f);
    for (int step = 0; step < 120; ++step) {
        physics.simulate(1.0f / 60.0f);
    }
    const glm::vec3 debugApex = physics.playerFootPosition();
    if (debugApex.x - debugStart.x < 15.0f || debugApex.y - debugStart.y < 11.0f ||
        physics.playerGrounded()) {
        std::cerr << "debug movement did not sustain fast travel and ascent\n";
        return 9;
    }

    physics.setPlayerDebugMovement(glm::vec2(-8.0f, 0.0f), 0.0f);
    for (int step = 0; step < 45; ++step) {
        physics.simulate(1.0f / 60.0f);
    }
    const glm::vec3 fallingPosition = physics.playerFootPosition();
    if (physics.playerLinearVelocity().y >= 0.0f || fallingPosition.y >= debugApex.y ||
        debugApex.x - fallingPosition.x < 5.5f) {
        std::cerr << "releasing debug ascent did not restore falling and air steering\n";
        return 10;
    }

    physics.setPlayerFootTraction(glm::vec2(0.0f), 0.0f, 1.0f);
    physics.simulate(1.0f / 60.0f);
    if (std::abs(physics.playerLinearVelocity().x) > 0.1f) {
        std::cerr << "exiting debug movement left horizontal momentum in the air\n";
        return 11;
    }
    for (int step = 0; step < 120; ++step) {
        physics.simulate(1.0f / 60.0f);
    }
    if (!physics.playerGrounded()) {
        std::cerr << "player did not land after exiting debug movement: y="
                  << physics.playerFootPosition().y << '\n';
        return 12;
    }

    const auto clicked = physics.raycastTerrain({2.0f, 8.0f, 1.0f}, {0.0f, -1.0f, 0.0f}, 12.0f);
    if (!clicked || std::abs(clicked->y - 0.4f) > 0.01f ||
        physics.raycastTerrain({2.0f, 8.0f, 1.0f}, {0.0f, 1.0f, 0.0f}, 12.0f)) {
        std::cerr << "terrain picking did not distinguish ground from sky\n";
        return 17;
    }
    physics.createPlayer({-2.0f, 0.025f, 0.0f}, 1.58f, 0.27f, false);
    physics.setPlayerFootTraction(glm::vec2(0.0f), 2.0f, 1.0f, glm::vec2(clicked->x, clicked->z));
    for (int frame = 0; frame < 6; ++frame) physics.simulate(0.1f);
    if (physics.playerFootPosition().x <= -1.9f) {
        std::cerr << "player did not move toward the first destination\n";
        return 18;
    }
    const glm::vec2 nextDestination(-3.0f, -1.0f);
    physics.setPlayerFootTraction(glm::vec2(0.0f), 2.0f, 1.0f, nextDestination);
    // A low render rate can advance several physics steps per movement request.
    for (int frame = 0; frame < 48; ++frame) physics.simulate(0.1f);
    const glm::vec3 arrival = physics.playerFootPosition();
    const glm::vec3 arrivalVelocity = physics.playerLinearVelocity();
    if (!physics.playerReachedMoveDestination() ||
        glm::distance(glm::vec2(arrival.x, arrival.z), nextDestination) > VulkCore::PhysicsWorld::kPlayerArrivalRadius ||
        glm::length(glm::vec2(arrivalVelocity.x, arrivalVelocity.z)) > 0.05f) {
        std::cerr << "player did not stop at the latest destination, x=" << arrival.x
                  << ", z=" << arrival.z << ", vx=" << arrivalVelocity.x << ", vz=" << arrivalVelocity.z << '\n';
        return 19;
    }

    constexpr std::uint32_t kPropId = 1;
    physics.removePlayer();
    physics.placeGravityBox(kPropId, {-4.0f, 3.0f, 0.0f}, {0.4f, 0.5f, 0.4f});
    for (int step = 0; step < 10; ++step) physics.simulate(1.0f / 60.0f);
    const auto fallingProp = physics.gravityBoxRenderCenter(kPropId);
    if (!fallingProp || fallingProp->y >= 3.0f || fallingProp->y <= 0.5f) {
        std::cerr << "gravity box did not fall from its spawn position\n";
        return 13;
    }
    // Resizing or moving in the editor updates the collider and clears its momentum.
    physics.placeGravityBox(kPropId, {-5.0f, 3.0f, 0.0f}, {0.4f, 0.8f, 0.4f});
    for (int step = 0; step < 180; ++step) physics.simulate(1.0f / 60.0f);
    const auto restingProp = physics.gravityBoxRenderCenter(kPropId);
    if (!restingProp || std::abs(restingProp->y - 0.8f) > 0.06f || std::abs(restingProp->x + 5.0f) > 0.06f) {
        std::cerr << "resized gravity box did not settle with its base on the terrain\n";
        return 14;
    }
    physics.createPlayer({-5.0f, 1.8f, 0.0f}, 1.58f, 0.27f);
    for (int step = 0; step < 120; ++step) physics.simulate(1.0f / 60.0f);
    if (!physics.playerGrounded() || std::abs(physics.playerFootPosition().y - 1.6f) > 0.08f) {
        std::cerr << "player did not settle on the placed box\n";
        return 15;
    }
    physics.removeGravityBox(kPropId);
    if (physics.gravityBoxRenderCenter(kPropId)) {
        std::cerr << "removed gravity box was still present\n";
        return 16;
    }
    // Verify the dash covers four metres in 15 fixed steps and stops on open ground.
    physics.createPlayer(glm::vec3(-2.0f, 0.04f, 4.0f), 1.58f, 0.27f, false);
    for (int step = 0; step < 30; ++step) physics.simulate(1.0f / 60.0f);
    const glm::vec3 beforeDash = physics.playerFootPosition();
    if (!physics.startPlayerDash(glm::vec2(0.0f, -16.0f), 0.25f) || physics.jump(6.2f)) {
        std::cerr << "grounded dash was rejected or accepted a simultaneous jump\n";
        return 20;
    }
    for (int step = 0; step < 15; ++step) physics.simulate(1.0f / 60.0f);
    const glm::vec3 afterDash = physics.playerFootPosition();
    if (physics.playerDashing() || std::abs(beforeDash.z - afterDash.z - 4.0f) > 0.15f ||
        std::abs(physics.playerLinearVelocity().z) > 0.1f) {
        std::cerr << "unexpected dash distance or remaining velocity: " << beforeDash.z - afterDash.z << '\n';
        return 21;
    }
    physics.moveCharacterCapsule(1, {-2, 0, -2}, 1.8f, 0.32f);
    if (!physics.startPlayerDash({0, -16}, 0.25f)) return 22;
    for (int step = 0; step < 15; ++step) physics.simulate(1.0f / 60.0f);
    const float blocked = physics.playerFootPosition().z;
    if (blocked < -1.47f || blocked > -1.25f) {
        std::cerr << "dash did not stop at capsule: " << blocked << '\n';
        return 23;
    }
    for (int step = 1; step <= 60; ++step) {
        physics.moveCharacterCapsule(1, {-2, 0, -2 + step / 60.0f}, 1.8f, 0.32f);
        physics.simulate(1.0f / 60.0f);
    }
    if (physics.playerFootPosition().z < -0.48f) {
        std::cerr << "patrolling capsule passed through player\n";
        return 24;
    }
    physics.removeCharacterCapsule(1);
    physics.setPlayerDebugMovement({0, -3}, 0);
    for (int step = 0; step < 60; ++step) physics.simulate(1.0f / 60.0f);
    if (physics.playerFootPosition().z > -2) return 25;
    // E must pick the aimed opponent, phase through it, and restore contacts afterward.
    physics.createPlayer({-4, 0.02f, 4}, 1.58f, 0.27f, false);
    const auto advance = [&](int steps) {
        for (int i = 0; i < steps; ++i) physics.simulate(1.0f / 60.0f);
    };
    advance(30);
    physics.moveCharacterCapsule(10, {-4, 0, 1}, 2.4f, 0.45f);
    physics.moveCharacterCapsule(11, {-4, 0, -2}, 2.4f, 0.45f);
    using Ray = VulkCore::PhysicsWorld::AimRay;
    const Ray aim{{-4, 1, 8}, {0, 0, -1}};
    const auto front = physics.characterHitDistance(10, aim);
    const auto back = physics.characterHitDistance(11, aim);
    physics.moveCharacterCapsule(12, {-4, -4, 1}, 2.4f, 0.45f);
    if (!front || !back || *front >= *back || physics.characterHitDistance(10, {{-2, 1, 8}, {0, 0, -1}}) ||
        physics.characterHitDistance(12, {{-4, 2, 1}, {0, -1, 0}})) {
        std::cerr << "Character picking ignored range, ordering, or terrain occlusion\n";
        return 50;
    }
    physics.removeCharacterCapsule(12);
    if (!physics.dashTargetDistance(10, Ray{{-4, 1, 8}, {0, 0, -1}}) ||
        physics.dashTargetDistance(10, Ray{{-2, 1, 8}, {0, 0, -1}}) ||
        physics.startDashThrough(11, 0.25f) || physics.startDashThrough(99, 0.25f)) {
        std::cerr << "target aim or range check failed\n";
        return 26;
    }
    if (!physics.startDashThrough(10, 0.25f)) return 27;
    if (!physics.characterHitDistance(10, aim)) return 51;
    advance(15);
    if (physics.playerFootPosition().z > -1.1f || physics.startDashThrough(10, 0.25f) ||
        !physics.startDashThrough(11, 0.25f)) {
        std::cerr << "target dash or chaining failed at " << physics.playerFootPosition().z << '\n';
        return 28;
    }
    advance(15);
    if (physics.playerFootPosition().z > -5.8f) return 29;
    physics.setPlayerDebugMovement({0, 3}, 0);
    advance(90);
    if (physics.playerFootPosition().z > -2.6f) {
        std::cerr << "contact was not restored after targeted dash\n";
        return 30;
    }
    physics.setPlayerFootTraction({}, 0, 1);
    advance(300);
    if (!physics.startDashThrough(11, 0.25f)) return 31;
    advance(15);
    if (physics.playerFootPosition().z > 0.4f) {
        std::cerr << "dash ignored a second, unselected opponent\n";
        return 32;
    }
    // A fast wind can pass completely through a target between two frames.
    physics.moveCharacterCapsule(20, {-5, 0, 6}, 2, 0.4f);
    physics.moveCharacterCapsule(21, {-5, 0, 8}, 2, 0.4f);
    const VulkCore::PhysicsWorld::CapsuleMotion wind{{-8, 0, 6}, {-2, 0, 6}, 3, 1};
    if (physics.tryKnockUp(21, wind, 9) || !physics.tryKnockUp(20, wind, 9) ||
        physics.tryKnockUp(20, wind, 9)) return 33;
    advance(15);
    const float rising = physics.airborneFootHeight(20).value_or(-1);
    physics.moveCharacterCapsule(20, {-4, 0, 6}, 2, 0.4f);
    advance(16);
    const float apex = physics.airborneFootHeight(20).value_or(-1);
    advance(15);
    const float falling = physics.airborneFootHeight(20).value_or(-1);
    if (rising < 1.4f || apex < 2.0f || apex > 2.3f || falling >= apex || falling <= 0) {
        std::cerr << "Unexpected launch arc: " << rising << ", " << apex << ", " << falling << '\n';
        return 34;
    }
    advance(25);
    if (physics.airborneFootHeight(20)) return 35;
    physics.moveCharacterCapsule(20, {5, 1, 5}, 2, 0.4f);
    advance(2);
    const VulkCore::PhysicsWorld::CapsuleMotion overlap{{5, 1, 5}, {5, 1, 5}, 3, 1};
    if (!physics.tryKnockUp(20, overlap, 9)) return 36;
    advance(75);
    if (physics.airborneFootHeight(20)) return 37;
    // R should preserve a late Q hit through the strike and release it on impact.
    physics.createPlayer({-5, 0.02f, 0}, 1.58f, 0.27f, false);
    advance(10);
    if (physics.startAirStrike(1.36f)) return 38;
    physics.moveCharacterCapsule(20, {-5, 0, 6}, 2, 0.4f);
    if (!physics.tryKnockUp(20, wind, 9) || !physics.tryKnockUp(21,
        {{-5, 0, 8}, {-5, 0, 8}, 3, 1}, 9)) return 39;
    advance(50);
    const auto facing = physics.startAirStrike(1.36f);
    if (!facing || facing->y < 0.99f || physics.startAirStrike(1.36f)) return 40;
    advance(35);
    const auto strikePosition = physics.playerFootPosition();
    if (!physics.airStrikeActive() || strikePosition.y < 2 || strikePosition.z < 4.8f ||
        strikePosition.z > 5.2f || physics.airborneFootHeight(20).value_or(0) < 2 ||
        physics.airborneFootHeight(21)) return 41;
    advance(55);
    if (physics.airStrikeActive() || !physics.playerGrounded() || physics.airborneFootHeight(20)) return 42;
    if (!physics.tryKnockUp(20, wind, 9) || !physics.startAirStrike(1.36f)) return 43;
    advance(7);
    physics.removeCharacterCapsule(20);
    advance(60);
    if (physics.airStrikeActive() || !physics.playerGrounded()) return 44;

    const auto chest = physics.playerFootPosition() + glm::vec3(0, 1, 0);
    if (physics.hitPlayerWithStone(chest + glm::vec3(1, 0, 0), {1, 0})) return 45;
    if (!physics.hitPlayerWithStone(chest, {1, 0})) return 46;
    advance(2);
    if (physics.playerLinearVelocity().x <= 0 || physics.playerLinearVelocity().y <= 0) return 47;
    if (physics.hitPlayerWithWeapon(chest + glm::vec3(1, 0, 0), {1, 0}) ||
        physics.hitPlayerWithWeapon(chest - glm::vec3(4, 0, 0), {1, 0}) ||
        !physics.hitPlayerWithWeapon(chest - glm::vec3(1, 0, 0), {1, 0})) return 48;
    return 0;
}
