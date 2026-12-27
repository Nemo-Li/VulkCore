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
    check(world.gravity.at(0).has_value(), "dynamic collider not restored");
    node.renderEnabled = false;
    world.updateTransforms(doc, input);
    check(!physics.gravityBoxRenderCenter(0), "hidden collider retained");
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
    patrol.walking = false;
    tick();
    check(near(mesh.vertices[1].position.x, 1), "idle clip");
    patrol.walking = true;
    tick();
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
    instance.vertexCount = 10;
    check(tick().empty(), "out-of-bounds upload");
}

void replayPlayerSetup() {
    MeshData mesh;
    mesh.additionalNodes.emplace_back().nodeId = kPlayerSceneNodeId;
    auto& player = mesh.skeletalAnimationInstances.emplace_back();
    player.ownerNodeId = player.rootNodeId = kPlayerSceneNodeId;
    for (const char* name : {"Run", "Run1", "Dash", "Spell3", "Attack2", "Spell1Wind"}) {
        auto& clip = mesh.skeletalAnimations.emplace_back();
        clip.name = name;
        clip.durationTicks = 12;
        clip.ticksPerSecond = 24;
        ++player.animationCount;
    }
    const auto setup = preparePlayerAnimation(mesh, 1);
    check(setup.clips.run == 1 && setup.clips.dash == 3 && setup.clips.skills[0] == 5,
        "player clip priority");
    check(near(setup.cycleDurationSeconds, 0.5f) && near(setup.clips.dashDuration, 0.5f) &&
        setup.skillDurations[0] == 0.5f && !player.enabled && !player.playing, "player setup");
}
} // namespace

int main() {
    try {
        replayPatrol();
        replayTransforms();
        replayGravity();
        replaySkinning();
        replayPlayerSetup();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
