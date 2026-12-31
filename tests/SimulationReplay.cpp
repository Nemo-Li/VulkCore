#include "vulkcore/Simulation/SimulationWorld.hpp"
#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Scene/SceneSerializer.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

#include <cmath>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
using namespace VulkCore;

void check(bool passed, const char* message) {
    if (!passed) throw std::runtime_error(message);
}

bool near(float a, float b) {
    return std::abs(a - b) < 0.0001f;
}

void replayTransforms() {
    SceneDocument doc;
    SimulationWorld world;
    auto& root = doc.mesh.hierarchy;
    root.transformTranslation.x = 2;
    root.rotationAnimationEnabled = true;
    root.rotationAnimationSpeedDegrees.z = 90;
    auto& child = root.children.emplace_back();
    child.nodeId = 1;
    child.transformTranslation.x = 4;
    auto& player = doc.mesh.additionalNodes.emplace_back();
    player.nodeId = 2;
    player.objectType = SceneObjectType::Player;

    TransformInput input;
    input.modelScale = 2;
    input.elapsedSeconds = 1;
    input.playerTransform[3].x = 7;
    check(!world.updateTransforms(doc, input), "animation dirtied document");
    check(near(world.transforms.at(1)[3].x, 1) && near(world.transforms.at(1)[3].y, 2),
        "parent rotation, scale or translation order");
    check(near(world.transforms.at(2)[3].x, 7), "independent player root");
    input.selected = doc.reference(1);
    input.editMovement.y = 2;
    check(world.updateTransforms(doc, input) && near(child.transformTranslation.x, 6), "edit in parent space");
    doc.invalidate(1);
    check(!world.updateTransforms(doc, input), "stale selection moved a node");
    root.renderEnabled = false;
    input.previewNode = 1;
    input.previewTransform[3].y = 12;
    world.updateTransforms(doc, input);
    check(!world.visibility.at(1) && world.visibility.at(2), "hidden parent");
    check(near(world.transforms.at(1)[3].y, 12), "preview matrix");
    root.renderEnabled = true;
    doc.removed.insert(0);
    world.updateTransforms(doc, input);
    check(!world.visibility.at(1), "removed parent");
}

void replayStoneAttack() {
    SceneDocument doc;
    SimulationWorld world;
    doc.patrols[0].offset = {10, 0};
    auto& instance = doc.mesh.skeletalAnimationInstances.emplace_back();
    doc.mesh.skeletalAnimations.emplace_back().name = "Catch_Stone";
    doc.mesh.skeletalAnimations.emplace_back().name = "Attack_Throw";
    instance.animationCount = 1;
    TransformInput input;
    input.deltaSeconds = 1.f / 60;
    input.playerPosition = glm::vec3(0, 0, 5);
    auto& state = world.patrolStates[0];
    const auto tick = [&] { world.updateTransforms(doc, input); };
    tick();
    check(state.walking && !state.attack, "incomplete throw animation stopped patrol");
    instance.animationCount = 2;
    input.playerPosition->z = 10;
    tick();
    check(state.walking && !state.attack, "distant player triggered stone");
    input.playerPosition->z = 5;
    const float distance = state.distance;
    for (int i = 0; i < 114; ++i) tick();
    check(state.attack && state.attack->flight > 0 && !state.walking && near(distance, state.distance),
        "stone release or patrol pause");
    input.playerPosition->x = 5;
    tick();
    check(near(state.attack->target.x, 0), "stone tracked player after release");
    for (int i = 0; i < 45; ++i) tick();
    check(!state.attack && state.walking && state.cooldown > 0, "patrol recovery");
    input.editing = true;
    tick();
    check(!state.attack && state.cooldown == 0, "editor attack reset");
}

void replayCamp() {
    SceneDocument doc;
    SimulationWorld world;
    doc.patrols[0].offset = glm::vec2(0);
    doc.patrols[0].idleClip = "Dance_Loop";
    auto& instance = doc.mesh.skeletalAnimationInstances.emplace_back();
    for (const char* name : {"Catch_Stone", "Attack_Throw", "Attack_Small", "Dance_Loop", "Weapon_Catch",
                             "Weapon_Catch_Shield"})
        doc.mesh.skeletalAnimations.emplace_back().name = name;
    instance.animationCount = 6;
    instance.boneCount = 2;
    doc.mesh.skeletonBones.emplace_back().name = "Weapon_R";
    doc.mesh.skeletonBones.emplace_back().name = "Weapon_L";
    doc.mesh.additionalNodes.emplace_back().nodeId = 1;
    doc.mesh.additionalNodes.emplace_back().nodeId = 2;
    doc.attachments.push_back({0, 1, "Weapon_L", true});
    doc.attachments.push_back({0, 2, "Weapon_R", true});
    TransformInput input;
    input.deltaSeconds = 1.f / 60;
    input.playerPosition = glm::vec3(0, 0, 12);
    input.groundHeight = [](glm::vec2) { return 0.f; };
    auto& state = world.patrolStates[0];
    const auto tick = [&] { world.updateTransforms(doc, input); };
    for (int i = 0; i < 300; ++i) tick();
    check(!state.walking && state.animationTime > 4 && state.distance == 0, "camp did not stay idle");
    PlayerController player;
    const auto weaponPosition = [&] {
        world.updateAnimations(doc, 0, 2, player, std::nullopt);
        check(world.visibility.at(2), "weapon disappeared");
        return glm::vec3(world.transforms.at(2)[3]);
    };
    const auto spot = weaponPosition();
    const auto shieldSpot = world.transforms.at(1);
    check(world.visibility.at(1) && shieldSpot[3].x > spot.x && shieldSpot[3].z > 2, "shield not beside weapon");
    check(state.equipment && state.equipment->onGround() && spot.z > 2 && spot.y < 0.2f, "weapon not on ground");
    input.playerPosition = glm::vec3(10, 0, 0);
    tick();
    check(!state.attack && state.walking && state.pursuit.y > 0 && near(state.pursuit.x, 0),
        "did not approach weapon first");
    input.playerPosition = glm::vec3(4, 0, 0);
    for (int i = 0; i < 100 && state.equipment->onGround(); ++i) {
        check(weaponPosition() == spot && !state.attack && !state.swing, "weapon moved before grab");
        tick();
    }
    check(state.equipment->phase == CampEquipment::Phase::Pickup && !state.walking &&
        !state.equipment->onGround() && weaponPosition() != spot, "weapon did not attach during pickup");
    check(world.transforms.at(1) == shieldSpot, "shield moved before its pickup");
    for (int i = 0; i < 260 && !state.swing; ++i) tick();
    check(state.swing && !state.walking && !state.attack, "missing weapon swing");
    check(weaponPosition() != spot && world.visibility.at(1) && world.transforms.at(1) != shieldSpot,
        "equipment not carried in combat");
    input.playerPosition = glm::vec3(15, 0, 0);
    for (int i = 0; i < 120; ++i) tick();
    check(state.engaged && state.walking && state.pursuit.x > 2.5f, "guard dropped pursuit outside alert range");
    input.playerPosition = glm::vec3(21, 0, 0);
    bool returning = false, putDownShield = false;
    for (int i = 0; i < 420; ++i) {
        tick();
        const auto& gear = *state.equipment;
        if (gear.phase == CampEquipment::Phase::Return)
            returning |= state.walking && !gear.onGround() && !gear.shieldOnGround();
        if (gear.phase == CampEquipment::Phase::PutDown && gear.shieldOnGround() && !gear.onGround())
            putDownShield |= weaponPosition() != spot && world.transforms.at(1) == shieldSpot;
    }
    check(returning && putDownShield && weaponPosition() == spot && world.transforms.at(1) == shieldSpot,
        "equipment did not return to its original ground positions");
    check(!state.walking && !state.swing && glm::length(state.pursuit) < 0.001f, "failed to return to camp");
    input.playerPosition = glm::vec3(0, 0, 1);
    tick();
    check(!state.swing && state.walking && state.equipment->onGround(), "skipped second pickup");
    for (int i = 0; i < 170 && !state.swing; ++i) tick();
    check(state.swing.has_value(), "missing second swing");
    doc.attachments.back().equipped = false;
    tick();
    check(!state.swing && state.attack && state.equipment->shieldOnGround(), "shield blocked disarmed stone attack");
    doc.attachments.back().equipped = true;
    tick();
    check(!state.attack && state.equipment && state.equipment->onGround(), "arming did not cancel throw");
    doc.attachments.front().equipped = false;
    for (int i = 0; i < 130 && !state.swing; ++i) tick();
    check(state.swing && !state.equipment->shield, "weapon-only pickup");
    input.playerPosition.reset();
    for (int i = 0; i < 150; ++i) tick();
    check(state.equipment->onGround() && !state.walking && weaponPosition() == spot &&
        !world.visibility.at(1), "weapon-only return or unequipped shield visible");
}

void replayGuardSpacing() {
    PhysicsWorld physics;
    SceneDocument doc;
    SimulationWorld world;
    TransformInput input;
    input.physics = &physics;
    input.playerPosition = glm::vec3(0, 0, 3.5f);
    input.groundHeight = [](glm::vec2 p) { return p.x * 0.05f; };
    // All four chase from the same side. The rear guards must pass the first one.
    for (unsigned id = 1; id <= 4; ++id) {
        auto& node = doc.mesh.hierarchy.children.emplace_back();
        node.nodeId = id;
        node.hasBounds = true;
        node.boundsMinimum = {-0.5f, 0, -0.5f};
        node.boundsMaximum = {0.5f, 2.4f, 0.5f};
        node.transformTranslation.z = -2.4f * (id - 1);
        doc.characterCapsules[id] = {2.4f, 0.68f};
        doc.patrols[id].offset = {0, 0};
        doc.patrols[id].speed = 1.8f;
        doc.attachments.push_back({id, id + 10, "Weapon_R", true});
    }
    const auto tick = [&] {
        world.updateTransforms(doc, input);
        physics.simulate(input.deltaSeconds);
        for (unsigned id = 1; id <= 4; ++id) {
            const auto body = physics.characterTarget(id).value();
            check(near(body.radius, 0.68f) && glm::distance(body.foot, glm::vec3(world.transforms.at(id)[3])) < 0.001f,
                "steering desynchronized guard body and pose");
            for (unsigned other = 1; other < id; ++other) {
                auto d = body.foot - physics.characterTarget(other)->foot;
                check(std::hypot(d.x, d.z) >= 1.799f, "guards crowded each other");
            }
        }
    };
    for (int i = 0; i < 480; ++i) {
        input.deltaSeconds = i % 2 ? 1.f / 60 : 1.f / 30;
        tick();
    }
    for (unsigned id = 1; id <= 4; ++id) {
        check(glm::distance(physics.characterTarget(id)->foot, *input.playerPosition) < 2.3f,
            "guard queued behind the leader instead of spreading out");
    }
    input.playerPosition = glm::vec3(0, 0, 30);
    for (int i = 0; i < 600; ++i) tick();
    for (unsigned id = 1; id <= 4; ++id)
        check(glm::length(world.patrolStates.at(id).pursuit) < 0.01f, "guard blocked on the way home");
}

void replayPatrol() {
    SceneDocument doc;
    SimulationWorld world;
    auto& node = doc.mesh.hierarchy;
    node.boundsMinimum = glm::vec3(-1);
    node.boundsMaximum = glm::vec3(1);
    auto& route = doc.patrols[0];
    route.offset = {1, 0};
    route.speed = 2;
    route.wait = 0.5f;
    doc.models.push_back({0, std::filesystem::absolute("enemy.glb")});
    const auto serialize = [&] {
        SceneSnapshot snapshot(doc);
        snapshot.resources.savedPatrols = doc.patrols;
        std::ostringstream out;
        snapshot.write(out, std::filesystem::absolute("patrol.scene"));
        return out.str();
    };
    check(serialize().find("node_patrol ") != std::string::npos, "missing patrol record");
    TransformInput input;
    input.deltaSeconds = 0.25f;
    input.groundHeight = [](glm::vec2 p) { return 2 + p.x; };
    const auto tick = [&] {
        const auto before = serialize();
        check(!world.updateTransforms(doc, input), "patrol dirtied document");
        check(node.transformTranslation == glm::vec3(0), "patrol moved authored origin");
        check(serialize() == before, "patrol changed serialized scene");
        return world.patrolStates.at(0);
    };
    auto state = tick();
    check(state.walking && near(state.distance, 0.5f) && near(world.transforms.at(0)[3].y, 3.5f),
        "stride and terrain height");
    state = tick();
    check(state.returning && state.walking && near(state.distance, 1), "endpoint");
    state = tick();
    check(!state.walking && near(state.animationTime, 0.25f) && near(state.waitRemaining, 0.25f), "idle transition");
    tick();
    state = tick();
    check(state.walking && near(state.distance, 0.5f) && near(world.transforms.at(0)[2].x, -1), "return facing");
    check(!tick().returning, "return to start");
    input.editing = true;
    check(near(tick().animationTime, 0), "editor reset");
    input.editing = false;
    input.groundHeight = [](glm::vec2 p) -> std::optional<float> {
        if (p.x > 0) return std::nullopt;
        return 0.0f;
    };
    state = tick();
    check(state.returning && !state.walking && near(state.distance, 0), "blocked route");
    node.renderEnabled = false;
    check(!tick().returning, "hidden patrol reset");
    doc.replaceMesh();
    check(doc.patrols.empty(), "old patrol leaked across documents");
}

void replayMushrooms() {
    PhysicsWorld physics;
    SimulationWorld world;
    SceneDocument doc;
    TransformInput input;
    input.physics = &physics;
    input.groundHeight = [](glm::vec2) { return 2.f; };
    input.playerSpawn = glm::vec3(25, 2, -40);
    input.playerPosition = glm::vec3(500, 2, 500);
    for (unsigned id = 1; id <= 5; ++id) {
        auto& node = doc.mesh.hierarchy.children.emplace_back();
        node.nodeId = id;
        node.hasBounds = true;
        node.boundsMinimum = {-.5f, 0, -.5f};
        node.boundsMaximum = {.5f, 1.5f, .5f};
        doc.characterCapsules[id] = {1.5f, .43f};
        doc.patrols[id].plantsMushrooms = true;
        doc.patrols[id].offset = glm::vec2(0);
    }
    world.updateTransforms(doc, input);
    for (unsigned id = 1; id <= 5; ++id) {
        const auto& route = *world.patrolStates.at(id).roamer;
        const auto distance = glm::distance(route.position, glm::vec2(25, -40));
        check(distance >= 5 && distance <= 14, "spawn used moving player or wrong range");
        for (unsigned other = 1; other < id; ++other) {
            check(glm::distance(route.position, world.patrolStates.at(other).roamer->position) >= 3,
                "overlapping spawns");
        }
    }
    auto& first = *world.patrolStates.at(1).roamer;
    const auto initialHeading = first.heading;
    first.plantIn = .25;
    input.deltaSeconds = .25f;
    world.updateTransforms(doc, input);
    check(world.mushrooms.size() == 1 && near(world.mushrooms[0].foot.y, 2), "grounded trap");
    for (int i = 1; i < 480; ++i) world.updateTransforms(doc, input);
    check(first.heading != initialHeading && world.mushrooms.size() == 5, "random legs or early planting");
    world.updateTransforms(doc, input);
    check(world.mushrooms.size() == 6, "120-second interval");
    world.mushrooms = {{{0, 0, 0}, 1, std::nullopt}};
    input.playerPosition = glm::vec3(0, 1.2f, 0);
    world.updateMushrooms(input);
    check(world.movementFactor() == 1, "jump triggered trap");
    input.playerPosition = glm::vec3(-1.2f, 0, 0);
    world.previousFoot.reset();
    world.updateMushrooms(input);
    input.playerPosition->x = 1.2f;
    world.updateMushrooms(input);
    check(world.mushrooms.front().blastAge && near(world.movementFactor(), .6f), "dash missed trap");
    for (int i = 0; i < 4; ++i) world.updateMushrooms(input);
    check(world.mushrooms.empty() && near(world.slowSeconds, 2), "exploded trap persisted");
    world.mushrooms.push_back({*input.playerPosition, 1, std::nullopt});
    world.updateMushrooms(input);
    check(near(world.movementFactor(), .6f) && near(world.slowSeconds, 3), "slow should refresh");
    for (int i = 0; i < 12; ++i) world.updateMushrooms(input);
    check(world.movementFactor() == 1, "slow did not expire");
}

void replayCharacterContacts() {
    PhysicsWorld physics;
    using Motion = PhysicsWorld::CapsuleMotion;
    const Motion across{{-2, 0, 0}, {2, 0, 0}, 2.4f, 0.45f};
    check(PhysicsWorld::characterPathsCollide(across, {{2, 0, 0}, {-2, 0, 0}, 2.4f, 0.45f}),
        "high speed capsule swap");
    check(!PhysicsWorld::characterPathsCollide(across, {{0, 3, 0}, {0, 3, 0}, 2.4f, 0.45f}),
        "separate elevations blocked");
    check(!PhysicsWorld::characterPathsCollide(across, {{-2.9f, 0, 0}, {-3, 0, 0}, 2.4f, 0.45f}),
        "departing characters blocked");

    SceneDocument doc;
    SimulationWorld world;
    TransformInput input;
    input.physics = &physics;
    input.deltaSeconds = 1.0f / 60;
    input.groundHeight = [](glm::vec2) { return 0.0f; };
    auto& nodes = doc.mesh.hierarchy.children;
    const auto add = [&](unsigned id, glm::vec2 start, glm::vec2 offset) {
        auto& node = nodes.emplace_back();
        node.nodeId = id;
        node.hasBounds = true;
        node.boundsMinimum = {-0.5f, 0, -0.5f};
        node.boundsMaximum = {0.5f, 2.4f, 0.5f};
        node.transformTranslation = {start.x, 0, start.y};
        doc.characterCapsules[id] = {2.4f, 0.45f};
        auto& patrol = doc.patrols[id];
        patrol.offset = offset;
        patrol.speed = 2;
        patrol.wait = 0.2f;
    };
    add(1, {-2, 0}, {4, 0});
    add(2, {2, 0}, {-4, 0});
    add(3, {-2, 10}, {4, 0});
    add(4, {0, 8}, {0, 4});
    // A queue closing in on a stationary, scaled character.
    add(5, {-2.28f, 20}, {5, 0});
    add(6, {-1.36f, 20}, {5, 0});
    add(7, {0, 20}, {0, 0});
    nodes.back().transformScaleFactor = 2;
    nodes[0].children.emplace_back().nodeId = 8;
    const auto pos = [&](unsigned id) { return glm::vec3(world.transforms.at(id)[3]); };
    bool turned = false;
    for (int frame = 0; frame < 300; ++frame) {
        check(!world.updateTransforms(doc, input), "contact modified scene");
        physics.simulate(input.deltaSeconds);
        check(pos(2).x - pos(1).x >= 0.899f, "head-on overlap");
        check(glm::distance(pos(3), pos(4)) >= 0.899f, "crossing overlap");
        check(pos(6).x - pos(5).x >= 0.899f && pos(7).x - pos(6).x >= 1.349f, "queue overlap");
        check(glm::distance(pos(1), pos(8)) < 0.001f, "child detached during contact");
        turned |= world.patrolStates.at(1).returning && pos(1).x < -1;
    }
    check(turned, "blocked patrol never retreated");
    const auto launch = pos(1);
    check(physics.tryKnockUp(1, {launch, launch, 3, 1}, 9), "wind missed patrol");
    for (int frame = 0; frame < 70; ++frame) {
        physics.simulate(input.deltaSeconds);
        check(!world.updateTransforms(doc, input), "launch modified scene");
        if (frame == 30) {
            check(pos(1).y > 2 && pos(1).x == launch.x && !world.patrolStates.at(1).walking,
                "patrol overrode launch");
            check(glm::distance(pos(1), pos(8)) < 0.001f, "child detached during launch");
        }
    }
    check(!physics.airborneFootHeight(1) && std::abs(pos(1).y - launch.y) < 0.001f, "patrol failed to land");
    nodes[1].renderEnabled = false;
    for (int i = 0; i < 165; ++i) {
        world.updateTransforms(doc, input);
        physics.simulate(input.deltaSeconds);
        if (pos(1).x > 0.5f) return;
    }
    check(false, "hidden patrol blocked character");
}

void replayColliderTypes() {
    PhysicsWorld physics;
    SceneDocument doc;
    SimulationWorld world;
    TransformInput input;
    input.physics = &physics;
    auto& root = doc.mesh.hierarchy.children.emplace_back();
    root.nodeId = 1;
    root.hasBounds = true;
    root.boundsMinimum = {-1,-2,-1};
    root.boundsMaximum = {1,2,1};
    root.meshPartIndices = {0};
    doc.mesh.vertices = {{{-1,-2,-1}}, {{1,-2,-1}}, {{0,2,-1}}, {{0,0,1}}};
    doc.mesh.indices = {0,1,2, 0,2,3, 0,3,1, 1,3,2};
    doc.mesh.parts.push_back({0, 12, 0, 1});
    for (const auto type : {ColliderType::Box, ColliderType::Sphere, ColliderType::Capsule,
            ColliderType::ConvexHull, ColliderType::Compound, ColliderType::TriangleMesh}) {
        doc.staticColliders[1] = type;
        world.updateTransforms(doc, input);
        const auto hit = physics.raycastTerrain({0,0,-5}, {0,0,1}, 8);
        check(hit && near(hit->z, type == ColliderType::Sphere ? -2.f : -1.f), "collider surface");
        std::vector<glm::vec3> lines;
        physics.appendColliderLines(1, lines);
        check(!lines.empty() && lines.size() % 2 == 0, "collider wireframe");
        if (type == ColliderType::Box) check(lines.size() == 24, "box edges");
        if (type == ColliderType::TriangleMesh || type == ColliderType::ConvexHull || type == ColliderType::Compound)
            check(lines.size() == 12, "tetrahedron edges");
    }
    doc.staticColliders.clear();
    world.colliderResets.push_back(1);
    world.updateTransforms(doc, input);
    check(!physics.raycastTerrain({0,0,-5}, {0,0,1}, 8), "disabled collider survived");
}

void replayCave() {
    PhysicsWorld physics;
    TerrainMeshData plane;
    plane.vertices = {{{-10, 0, -10}}, {{-10, 0, 10}}, {{10, 0, -10}}, {{10, 0, 10}}};
    plane.indices = {0, 1, 2, 2, 1, 3};
    physics.setTerrain(plane);
    SceneDocument doc;
    auto& cave = doc.mesh.hierarchy.children.emplace_back();
    cave.nodeId = 1;
    doc.staticColliders[1] = ColliderType::TriangleMesh;
    auto& wall = cave.children.emplace_back();
    wall.nodeId = 2;
    wall.meshPartIndices = {0};
    // Two entrance pillars and a solid rear wall. A box would close the opening at z=2.
    const auto addWall = [&](float left, float right, float z) {
        const auto i = static_cast<std::uint32_t>(doc.mesh.vertices.size());
        doc.mesh.vertices.insert(doc.mesh.vertices.end(), {
            {{left, 0, z}}, {{right, 0, z}}, {{right, 4, z}}, {{left, 4, z}}});
        doc.mesh.indices.insert(doc.mesh.indices.end(), {i, i + 1, i + 2, i, i + 2, i + 3});
    };
    addWall(-3, -1, 2);
    addWall(1, 3, 2);
    addWall(-3, 3, -2);
    doc.mesh.parts.push_back({0, 18, 0, 2});
    SimulationWorld world;
    TransformInput input;
    input.physics = &physics;
    world.updateTransforms(doc, input);
    const auto walk = [&](float x, float z, float speed) {
        physics.createPlayer({x, 0.02f, z}, 1.58f, 0.27f, false);
        for (int i = 0; i < 180; ++i) {
            physics.setPlayerDebugMovement({0, speed}, 0);
            physics.simulate(1.f / 60);
        }
        return physics.playerFootPosition().z;
    };
    const auto inside = walk(0, 4, -3);
    check(inside < -1 && inside > -2, "entrance blocked or back wall missing");
    check(walk(2, 4, -3) > 2 && walk(0, -4, 3) < -2, "outer rock surface missing");
    cave.transformTranslation.x = 5;
    cave.transformRotationDegrees.y = 90;
    cave.transformScaleFactor = 0.5f;
    world.updateTransforms(doc, input);
    const auto hit = physics.raycastTerrain({0, 1, 0}, {1, 0, 0}, 10);
    check(hit && near(hit->x, 4) && !physics.raycastTerrain({0, 1, 0}, {0, 0, -1}, 5), "stale cave pose");
    cave.renderEnabled = false;
    world.updateTransforms(doc, input);
    check(!physics.raycastTerrain({0, 1, 0}, {1, 0, 0}, 10), "hidden cave blocked player");
}

void replayGravity() {
    PhysicsWorld physics;
    TerrainMeshData plane;
    plane.vertices = {{{-10, 0, -10}}, {{-10, 0, 10}}, {{10, 0, -10}}, {{10, 0, 10}}};
    plane.indices = {0, 1, 2, 2, 1, 3};
    auto& chunk = plane.chunks.emplace_back();
    chunk.indexCount = 6;
    chunk.boundsMinimum = {-10, 0, -10};
    chunk.boundsMaximum = {10, 0, 10};
    physics.setTerrain(plane);

    SceneDocument doc;
    auto& node = doc.mesh.hierarchy;
    node.boundsMinimum = glm::vec3(-0.5f);
    node.boundsMaximum = glm::vec3(0.5f);
    node.transformTranslation.y = 3;
    SimulationWorld world;
    world.gravity.try_emplace(0);
    TransformInput input;
    input.physics = &physics;
    input.groundHeight = [](glm::vec2) { return 0.0f; };
    input.deltaSeconds = 1.0f / 60;
    world.updateTransforms(doc, input);
    for (int step = 0; step < 180; ++step) {
        physics.simulate(input.deltaSeconds);
        check(!world.updateTransforms(doc, input), "gravity dirtied editor");
        if (step == 15) check(world.transforms.at(0)[3].y < 3, "model did not fall");
    }
    check(std::abs(world.transforms.at(0)[3].y - 0.5f) < 0.06f, "model did not settle");
    doc.patrols[0].offset = {1, 0};
    world.updateTransforms(doc, input);
    check(!world.gravity.at(0) && world.transforms.at(0)[3].x > 0, "patrol collider handoff");
    input.editing = true;
    world.updateTransforms(doc, input);
    input.selected = doc.reference(0);
    input.editMovement = {0, 2, 0};
    world.updateTransforms(doc, input);
    input.editMovement = {};
    const float raised = node.transformTranslation.y;
    physics.simulate(input.deltaSeconds);
    world.updateTransforms(doc, input);
    check(raised > 2 && node.transformTranslation.y == raised && physics.gravityBoxRenderCenter(0),
        "gravity changed the edited height");
    input.editMovement = {0, -2, 0};
    world.updateTransforms(doc, input);
    input.editMovement = {};
    input.selected.reset();
    input.editing = false;
    doc.patrols.clear();
    world.updateTransforms(doc, input);
    check(world.gravity.at(0).has_value(), "dynamic collider not restored after editing");
    node.renderEnabled = false;
    world.updateTransforms(doc, input);
    check(!physics.gravityBoxRenderCenter(0), "hidden collider retained");

    // Exercise a scaled, moving character through the scene transform path.
    world.gravity.clear();
    input.editing = false;
    node.renderEnabled = node.hasBounds = true;
    node.transformScaleFactor = 1.3f;
    doc.characterCapsules[0] = {14, 2.5f};
    doc.patrols[0].offset = {10, 0};
    doc.patrols[0].speed = 0.8f;
    physics.createPlayer({4, 0.01f, 0}, 1.58f, 0.27f, false);
    for (int step = 0; step < 180; ++step) {
        world.updateTransforms(doc, input);
        physics.simulate(input.deltaSeconds);
    }
    check(physics.playerFootPosition().x > 4.9f, "scaled patrol failed to push player");
    node.renderEnabled = false;
    world.updateTransforms(doc, input);
    physics.setPlayerDebugMovement({-4, 0}, 0);
    for (int step = 0; step < 60; ++step) physics.simulate(input.deltaSeconds);
    check(physics.playerFootPosition().x < 2, "hidden character still blocks movement");
}

void replaySkinning() {
    SceneDocument doc;
    auto& mesh = doc.mesh;
    mesh.vertices.resize(5);
    for (auto& v : mesh.vertices) {
        v.position = {1, 0, 0};
        v.normal = {0, 1, 0};
    }
    mesh.bindPoseVertices = mesh.vertices;
    mesh.skinSourceVertices = mesh.vertices;
    mesh.skinSourceVertices[1].boneWeights.x = 1;
    mesh.skinSourceVertices[2].boneIndices.y = 1;
    mesh.skinSourceVertices[2].boneWeights = {0.25f, 0.75f, 0, 0};
    mesh.skeletonBones.emplace_back().nodeId = 0;
    mesh.skeletonBones.emplace_back().nodeId = 42; // Missing node uses its bind matrix.
    auto& walk = mesh.skeletalAnimations.emplace_back();
    walk.name = "Walk";
    walk.durationTicks = 1;
    walk.ticksPerSecond = 1;
    auto& channel = walk.channels.emplace_back();
    channel.nodeId = 0;
    channel.positionKeys = {{0, {0, 0, 0}}, {1, {4, 0, 0}}};
    auto& idle = mesh.skeletalAnimations.emplace_back();
    idle.name = "Idle";
    idle.durationTicks = 1;
    idle.ticksPerSecond = 1;
    auto& instance = mesh.skeletalAnimationInstances.emplace_back();
    instance.vertexStart = 1;
    instance.vertexCount = 3;
    instance.boneCount = 2;
    instance.animationCount = 2;
    instance.activeClip = 1;
    instance.timeSeconds = 0.125f;

    SimulationWorld world;
    PlayerController player;
    doc.patrols[0].walkClip = "missing";
    auto& patrol = world.patrolStates[0];
    patrol.walking = true;
    patrol.animationTime = 0.5f;
    const auto tick = [&] { return world.updateAnimations(doc, 0.25f, 2, player, std::nullopt); };
    auto ranges = tick();
    check(ranges.size() == 1 && ranges[0].start == 1 && ranges[0].count == 3, "dirty range");
    check(near(mesh.vertices[1].position.x, 3) && near(mesh.vertices[2].position.x, 1.5f),
        "walk fallback, single or blended bone");
    for (int i : {0, 3, 4}) check(near(mesh.vertices[i].position.x, 1), "outside range or unweighted vertex");
    check(instance.activeClip == 1 && near(instance.timeSeconds, 0.125f), "override changed authored clip");
    instance.playing = false;
    updateSkeletalMesh(mesh, 0, 2, {}, {}, ClipBlend{0, 0, 0.5f, 0.5f});
    check(near(mesh.vertices[1].position.x, 2), "transition did not blend a missing channel into bind pose");
    instance.playing = true;
    patrol.walking = false;
    tick();
    check(near(mesh.vertices[1].position.x, 1), "idle clip");
    mesh.skeletalAnimations[0].name = "Attack_Small";
    patrol.swing.emplace().time = 0.5f;
    tick();
    check(near(mesh.vertices[1].position.x, 3), "weapon swing pose");
    patrol.swing.reset();
    mesh.skeletalAnimations[0].name = "Walk";
    patrol.walking = true;
    mesh.vertices[1].position.x = -7;
    bool accepted = false;
    ranges = world.updateAnimations(doc, 0.25f, 2, player, std::nullopt,
        [&](const SkeletalAnimationInstance& actor, std::span<const SkinMatrix> palette) {
            accepted = actor.vertexStart == 1 && palette.size() == 2 && near(palette[0].position[3].x, 2);
            return true;
        });
    check(accepted && ranges.empty() && near(mesh.vertices[1].position.x, -7) &&
        near(mesh.skeletonBones[0].animatedSocket[3].x, 2), "Deferred skinning must still evaluate sockets");
    materializePose(mesh, instance);
    check(near(mesh.vertices[1].position.x, 3) && near(mesh.vertices[2].position.x, 1.5f) &&
        near(instance.timeSeconds, 0.125f), "Afterimage snapshot changed the pose or animation clock");
    doc.patrols[0].walkClip = "-";
    check(tick().size() == 1 && near(mesh.vertices[1].position.x, 1), "bind pose restore");
    check(tick().size() == 1 && tick().empty(), "bind pose upload across two frames");
    instance.activeClip = 0;
    instance.timeSeconds = 0.875f;
    world.updateAnimations(doc, 0.25f, 2, player, 0);
    check(near(instance.timeSeconds, 0.125f) && near(mesh.vertices[1].position.x, 1.5f), "preview loop");
    instance.looping = false;
    instance.playbackSpeed = -1;
    updateSkeletalMesh(mesh, 0.5f, 2);
    check(near(instance.timeSeconds, 0), "reverse clamp");
    auto& track = mesh.skeletalAnimations[0].channels.front();
    track.rotationKeys = {{0, {0, 0, 0, 1}}, {1, {0, 0, 1, 0}}};
    instance.playing = false;
    instance.timeSeconds = 0.5f;
    updateSkeletalMesh(mesh, 0.25f, 2);
    check(near(mesh.vertices[1].normal.x, -1) && near(mesh.vertices[1].normal.y, 0) &&
        near(glm::length(mesh.vertices[2].normal), 1), "rotated and normalized skin normals");
    mesh.skeletonBones[0].name = "Weapon_L";
    mesh.skeletonBones[0].offsetMatrix[3].x = 15; // sockets never include inverse bind.
    auto& equipment = mesh.additionalNodes.emplace_back();
    equipment.nodeId = 10;
    equipment.children.emplace_back().nodeId = 11;
    doc.attachments.push_back({0, 10, "Weapon_L", true, {1, 0, 0}, {0, 0, 90}, 2});
    const auto pose = [&] {
        world.transforms[0] = glm::mat4(1);
        world.transforms[0][3].x = 5;
        for (auto id : {10, 11}) {
            world.transforms[id] = glm::mat4(1);
            world.visibility[id] = true;
        }
        world.visibility[0] = true;
        world.updateAnimations(doc, 0, 2, player, 0);
    };
    pose();
    auto m = world.transforms.at(11);
    check(world.visibility.at(11) && near(m[3].x, 7) && near(m[3].y, 1) &&
        near(m[0].x, -2), "animated socket or grip correction");
    patrol.attack.emplace().time = StoneAttack::grab;
    pose();
    check(!world.visibility.at(10) && !world.visibility.at(11), "stone overlaps equipment");
    patrol.attack.reset();
    instance.enabled = false;
    pose();
    check(world.visibility.at(11) && near(world.transforms.at(11)[3].x, 6), "bind socket");
    doc.attachments.front().bone = "missing";
    pose();
    check(!world.visibility.at(11), "missing socket visible");
    instance.vertexCount = 10;
    check(tick().empty(), "out-of-bounds upload");
}

void replayPlayerSetup() {
    MeshData mesh;
    mesh.additionalNodes.emplace_back().nodeId = kPlayerSceneNodeId;
    auto& player = mesh.skeletalAnimationInstances.emplace_back();
    player.ownerNodeId = player.rootNodeId = kPlayerSceneNodeId;
    for (const char* name : {"Run", "Run1", "Dash", "Spell3", "Attack2", "Spell1Wind", "Attack_First", "Spell4"}) {
        auto& clip = mesh.skeletalAnimations.emplace_back();
        clip.name = name;
        clip.durationTicks = 12;
        clip.ticksPerSecond = 24;
        ++player.animationCount;
    }
    const auto setup = preparePlayerAnimation(mesh, 1);
    check(setup.clips.run == 1 && setup.clips.dash == 3 && setup.clips.skills[0] == 4,
        "accessory-only wind clip displaced the full-body attack fallback");
    check(setup.clips.skills[2] == setup.clips.dash && setup.skillDurations[2] == 0.5f,
        "E must continue the lunge animation beyond the dash");
    auto& cast = mesh.skeletalAnimations.emplace_back();
    cast.name = "Spell1C";
    cast.durationTicks = 30;
    cast.ticksPerSecond = 30;
    ++player.animationCount;
    for (const char* name : {"Yasuo_Idle1.anm", "Yasuo_Idle2.anm", "Yasuo_Skin01_Idle2.anm",
                             "Joke", "Taunt", "Laugh", "Yasuo_Skin01_Dance_loop.anm", "Idle_Out"}) {
        auto& clip = mesh.skeletalAnimations.emplace_back();
        clip.name = name;
        clip.durationTicks = 48;
        clip.ticksPerSecond = 24;
        ++player.animationCount;
    }
    const auto withCast = preparePlayerAnimation(mesh, 1);
    check(withCast.clips.basicAttack == 4 && near(withCast.clips.basicAttackDuration, 0.5f),
        "basic attack uses its own full-body clip");
    auto idle = withCast.clips.idle;
    check(idle.basic && idle.variants.size() == 2 && idle.gestures.size() == 4, "idle discovery");
    check(idle.gestures[0].gesture == PlayerGesture::Joke && idle.gestures[1].gesture == PlayerGesture::Taunt &&
        idle.gestures[2].gesture == PlayerGesture::Laugh && idle.gestures[3].gesture == PlayerGesture::Dance,
        "idle gestures retain their audio identity");
    idle.update(true, 9.75f);
    check(idle.current && idle.current->index == 9 && near(idle.time, 1.75f), "basic idle loop");
    idle.update(true, 0.25f);
    check(idle.current->index >= 10 && idle.current->index <= 11 && near(idle.time, 0), "idle at 10s");
    idle.update(true, 19.75f);
    check(!idle.gesture, "early gesture");
    idle.update(true, 0.5f);
    check(idle.current->index >= 12 && idle.current->index <= 15 && near(idle.time, 0.25f), "gesture at 30s");
    idle.update(true, 1.75f);
    check(!idle.gesture && near(idle.time, 0), "resume variant after gesture");
    idle.update(false, 0);
    check(!idle.current && idle.elapsed == 0, "interrupt idle");
    idle.update(true, 0.1f);
    check(idle.current->index == 9 && near(idle.time, 0.1f), "restart basic idle");
    check(withCast.clips.skills[0] == 8 && withCast.skillDurations[0] == 1.0f,
        "Q must play the full-body cast at its authored duration");
    check(setup.clips.skills[3] == 7 && setup.clips.aerialUltimate, "air strike clip priority");
    check(near(setup.cycleDurationSeconds, 0.5f) && near(setup.clips.dashDuration, 0.5f) &&
        setup.skillDurations[0] == 0.5f && !player.enabled && !player.playing, "player setup");
}
} // namespace

int main() {
    try {
        replayPatrol();
        replayStoneAttack();
        replayCamp();
        replayGuardSpacing();
        replayTransforms();
        replayColliderTypes();
        replayCave();
        replayGravity();
        replayCharacterContacts();
        replayMushrooms();
        replaySkinning();
        replayPlayerSetup();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
