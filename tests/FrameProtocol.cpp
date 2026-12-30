#include "vulkcore/Render/FramePlan.hpp"
#include "vulkcore/Renderer/Vulkan/SubmissionTracker.hpp"
#include "vulkcore/Runtime/FrameCoordinator.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <stdexcept>

using namespace VulkCore;

namespace {
void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void backendProtocol() {
    for (unsigned bits = 0; bits < 128; ++bits) {
        const bool loading = bits & 1, hdr = bits & 2, direct = bits & 4, snapshot = bits & 8;
        const bool post = bits & 16, preview = bits & 32, readback = bits & 64;
        const auto p = chooseFramePlan(loading, hdr, direct, snapshot, post ? 7 : 0, preview, readback);
        check(p.readback == readback && p.preview == (preview && !loading), "overlay/readback");
        if (loading) {
            check(p.path == FramePath::Loading && !p.snapshot && !p.offscreenOpaque && !p.postEffect, "loading isolation");
            continue;
        }
        check(p.snapshot == snapshot && p.postEffect == (post ? 7u : 0u), "snapshot/post");
        if (hdr) check(p.path == FramePath::Hdr && p.offscreenOpaque == snapshot, "HDR snapshot pass");
        else if (snapshot || post || !direct) check(p.path == FramePath::OffscreenSdr && p.offscreenOpaque, "legacy pass");
        else check(p.path == FramePath::DirectSdr && !p.offscreenOpaque, "direct pass");
    }

    SubmissionTracker queue;
    queue.acquired(2, 3);
    queue.submitted(0, 2);
    queue.acquired(0, 3);
    queue.submitted(1, 0);
    queue.signaled(0);
    check(queue.completed() == 1 && queue.last() == 2, "fence completion");
    queue.idle();
    check(queue.completed() == 2, "drain");
    const auto rejected = [](auto action) {
        try { action(); } catch (const std::logic_error&) { return true; }
        return false;
    };
    check(rejected([&] { queue.acquired(2, 2); }), "image count shrank");
    queue.acquired(1, 2);
    check(rejected([&] { queue.acquired(0, 2); }), "double acquire");
    check(rejected([&] { queue.submitted(0, 0); }), "wrong image");
    queue.submitted(0, 1);
    check(rejected([&] { queue.submitted(0, 1); }), "double submit");
    queue.signaled(0);
    queue.signaled(1);
    check(queue.completed() == 3, "serial regression");
}

void inheritedMaterials() {
    MeshData mesh;
    mesh.materials.resize(4);
    mesh.parts = {{0, 3, 0, 3}, {3, 3, 1, 3}, {6, 3, 1, 4}, {9, 3, 0, 5}, {12, 3, 1, 6}};
    mesh.hierarchy.nodeId = 1;
    mesh.hierarchy.materialOverride = 2;
    auto& child = mesh.hierarchy.children.emplace_back();
    child.nodeId = 2;
    child.materialOverride = 3;
    child.children.emplace_back().nodeId = 3;
    auto& invalid = child.children.emplace_back();
    invalid.nodeId = 4;
    invalid.materialOverride = 99;
    auto& root = mesh.additionalNodes.emplace_back();
    root.nodeId = 5;
    root.children.emplace_back().nodeId = 6;
    RenderWorldView world;
    world.bindSceneMesh(mesh);
    check(world.material(mesh.parts[0]) == 3 && world.material(mesh.parts[1]) == 3, "closest override wins");
    check(world.material(mesh.parts[2]) == 1 && world.material(mesh.parts[3]) == 0, "invalid and independent roots");
    child.materialOverride = -1;
    root.materialOverride = 3;
    world.bindSceneMesh(mesh);
    check(world.material(mesh.parts[1]) == 2 && world.material(mesh.parts[4]) == 3, "live parent edits");
    root.materialOverride = mesh.hierarchy.materialOverride = -1;
    world.bindSceneMesh(mesh);
    check(world.material(mesh.parts[0]) == 0 && world.material(mesh.parts[1]) == 1, "cleared overrides");
}

void visibility() {
    MeshPart tile{0, 12, 0, kWaterChunkNodeBase};
    const TerrainChunkBounds off{{1.1f, 0, 0.2f}, {1.2f, 0.4f, 0.8f}};
    const TerrainChunkBounds on{{0, 0, 0.2f}, {0.4f, 0.4f, 0.8f}};
    tile.terrainBounds = off;
    MaterialData material;
    auto& shader = material.shaderConfiguration;
    shader.shader(ShaderStage::Vertex) = "shader_water.vert";
    shader.shader(ShaderStage::Fragment) = "shader_water.frag";
    material.waterShaderSettings.waveHeight = 0;
    RenderWorldView world;
    world.parts = {&tile, 1};
    world.materials = {&material, 1};
    world.shadows = true;
    FrameStorage storage;
    const auto extract = [&](bool effect = false) {
        storage.clear();
        RenderPacket packet;
        packet.needsOpaqueSnapshot = effect;
        packet.clipFromScene = glm::mat4(1);
        return RenderExtract::extract(world, storage, packet);
    };
    auto packet = extract();
    check(!packet.needsOpaqueSnapshot && packet.transparent.empty() && packet.terrainCandidates == 0 &&
          packet.casters.size() == 1 && packet.casters[0].bounds, "offscreen water still casts");
    check(extract(true).needsOpaqueSnapshot, "effect snapshot was lost");
    material.waterShaderSettings.waveHeight = 0.1f;
    material.waterShaderSettings.flowStrength = 1;
    check(extract().needsOpaqueSnapshot, "wave can enter the frustum");
    material.customParameters = true;
    material.shaderParameters0.w = 0;
    check(!extract().needsOpaqueSnapshot, "custom water amplitude");
    shader.shader(ShaderStage::Geometry) = "custom.geom";
    packet = extract();
    check(packet.needsOpaqueSnapshot && !packet.casters[0].bounds, "unknown displacement must fail open");

    material = MaterialData{};
    shader.shader(ShaderStage::Vertex) = "shader_terrain.vert";
    shader.shader(ShaderStage::Fragment) = "shader_terrain.frag";
    tile.nodeId = 1;
    tile.terrainBounds = TerrainChunkBounds{on.minimum, off.maximum};
    tile.terrainSections = {{{0, 3}, on}, {{3, 3}, on}, {{6, 3}, off}, {{9, 3}, on}};
    packet = extract();
    check(packet.opaque.size() == 2 && packet.opaque[0].indices.indexCount == 6 &&
          packet.opaque[1].indices.firstIndex == 9 && packet.opaque[1].indices.indexCount == 3 &&
          packet.casters.size() == 1 && packet.casters[0].terrainSections.size() == 4,
          "terrain section merging must keep independent shadow input");
    world.cullTerrain = false;
    packet = extract();
    check(packet.opaque.size() == 1 && packet.opaque[0].indices.indexCount == 12, "culling disabled");
}

void extraction() {
    MeshData mesh;
    mesh.materials.resize(4);
    mesh.materials[1].samplesOpaqueScene = true;
    mesh.materials[2].shaderConfiguration.shader(ShaderStage::Vertex) = "shader_terrain.vert";
    mesh.materials[3].shaderConfiguration.shader(ShaderStage::Vertex) = "shader_grass.vert";
    mesh.parts = {{0, 3, 0, 1}, {3, 3, 1, 2}, {6, 3, 2, 3}, {9, 3, 0, 4},
        {12, 3, 8, 5}, {15, 0, 3, kGrassLodNodeBase}};
    mesh.parts[2].terrainBounds = TerrainChunkBounds{glm::vec3(2), glm::vec3(3)};
    auto& model = mesh.hierarchy.children.emplace_back();
    model.boundsMinimum = glm::vec3(-1);
    model.boundsMaximum = glm::vec3(1);
    model.meshPartIndices = {1};
    model.children.emplace_back().meshPartIndices = {0};
    RenderWorldView world;
    world.parts = mesh.parts;
    world.materials = mesh.materials;
    world.visible = [](auto id) { return id != 4; };
    world.shadows = world.grassReady = world.bladeAlbedo = true;
    world.preview.emplace(PreviewView{mesh, 0, {0, 0, 3}, 45, 1.6f});
    ForestModel tree{{glm::vec3(-1), glm::vec3(1)}, {mesh.parts[0]}};
    tree.parts[0].lowerLods[1] = {21, 3};
    ForestInstance instance{0, glm::mat4(1), 2};
    world.models = {&tree, 1};
    world.placements = {&instance, 1};

    FrameStorage storage;
    mesh.vertices.resize(3);
    storage.patches.push_back({VertexTarget::Scene, 1, {mesh.vertices.data() + 1, 2}});
    storage.patches.push_back({VertexTarget::Preview, 0, mesh.vertices});
    storage.skinning.push_back({0, 0});
    storage.skinMatrices.push_back({glm::mat4(1), glm::mat4(1)});
    GrassDrawRange grass{};
    ParticleVertex vertex{};
    ParticleDrawRange batch{7, 0, 1};
    RenderPacket inputs;
    inputs.particles = {&batch, 1};
    inputs.particleVertices = {&vertex, 1};
    inputs.grassRanges = {&grass, 1};
    inputs.clipFromScene = glm::mat4(1);
    const auto packet = RenderExtract::extract(world, storage, inputs);
    check(packet.opaque.size() == 3 && packet.opaque[0].nodeId == 1 && packet.activeGrassLods[0], "opaque/grass");
    check(packet.opaque.back().indices.firstIndex == 21 && packet.placementLodCounts[2] == 1, "placement LOD");
    check(packet.transparent.size() == 1 && packet.needsOpaqueSnapshot, "snapshot");
    check(packet.terrainCandidates == 1 && packet.terrainCulled == 1 && packet.casters.size() == 4, "shadow culling");
    check(packet.preview && packet.preview->draws.size() == 2 && packet.preview->draws[1] == &mesh.parts[0] &&
        packet.preview->camera.projection[1][1] < 0, "preview order/projection");
    check(packet.patches.size() == 2 && packet.patches[0].vertices.data() == &mesh.vertices[1] &&
        packet.patches[1].target == VertexTarget::Preview, "borrowed patches");
    check(packet.skinning.size() == 1 && packet.skinMatrices.size() == 1 &&
        packet.skinMatrices.data() == storage.skinMatrices.data(), "borrowed skin palette");
    check(packet.particles.front().nodeId == 7 && packet.particleVertices.data() == &vertex, "particle batch");
    tree.meadowCrown = glm::vec2(5.3f, 3.5f);
    tree.parts.front().instances = {25, 900};
    inputs.worldEye = glm::vec3(0.0f);
    storage.clear();
    const auto close = RenderExtract::extract(world, storage, inputs);
    check(close.opaque.back().instances.count == 900 && close.opaque.back().foliageWidth == 1.0f,
        "the whole meadow crown must be visible at close range");
    inputs.worldEye.z = 220.0f;
    storage.clear();
    const auto far = RenderExtract::extract(world, storage, inputs);
    const auto& leaves = far.opaque.back();
    check(leaves.instances.first == 25 && leaves.instances.count > 100 && leaves.instances.count < 200 &&
        leaves.foliageWidth > 2.0f && far.casters.back().instances.count == leaves.instances.count &&
        far.casters.back().foliageWidth == leaves.foliageWidth, "distant leaf coverage must match its shadow");
    MeshPart rock{7, 30, 0};
    MeadowDetailRange detail{0, tree.bounds, glm::mat4(1), {1,2}};
    world.detailParts = {&rock,1};
    world.detailRanges = {&detail,1};
    inputs.detailInstances = mesh.vertices;
    storage.clear();
    const auto field = RenderExtract::extract(world, storage, inputs);
    check(field.opaque.back().streamed && field.opaque.back().instances.first == 1 &&
        field.casters.back().streamed && field.casters.back().instances.count == 2, "field instance binding");
    MeshPart drift{8, 6, 1};
    drift.castsShadow = false;
    mesh.materials[1].blendMode = MaterialData::BlendMode::AlphaBlend;
    world.detailParts = {&drift,1};
    storage.clear();
    const auto air = RenderExtract::extract(world, storage, inputs);
    check(air.transparent.size() == 2 && air.transparent.back().streamed &&
        air.transparent.back().instances.count == 2 && !air.casters.back().streamed,
        "transparent field instances must use the detail buffer and skip the shadow pass");
    world.detailParts = {&rock,1};
    detail.streamed.count = 3;
    storage.clear();
    const auto invalid = RenderExtract::extract(world, storage, inputs);
    check(!invalid.opaque.back().streamed && !invalid.casters.back().streamed, "invalid field instance range");
    storage.clear();
    const auto empty = RenderExtract::extract({}, storage);
    check(empty.opaque.empty() && empty.patches.empty() && empty.skinning.empty() && empty.skinMatrices.empty() &&
        !empty.preview && empty.particles.empty(), "frame lifetime");
}

void forestBillboards() {
    constexpr auto woods = static_cast<std::uint32_t>(GrassLod::DistantWoods);
    MaterialData material;
    material.shaderConfiguration.shader(ShaderStage::Vertex) = kGrassVertexShader;
    MeshPart layer{0, 0, 0, kGrassLodNodeBase + woods};
    ForestModel tree{{glm::vec3(-1), glm::vec3(1)}, {{0, 6, 0}}};
    tree.billboard = ForestModel::Billboard{1, 9.0f};
    ForestInstance planted{0, glm::mat4(1), 2};
    RenderWorldView world;
    world.parts = {&layer, 1};
    world.materials = {&material, 1};
    world.models = {&tree, 1};
    world.forest = {&planted, 1};
    world.grassReady = world.shadows = true;
    GrassDrawRange range{GrassLod::DistantWoods, 0, 1};
    RenderPacket inputs;
    inputs.grassRanges = {&range, 1};
    FrameStorage storage;
    inputs.worldEye = {0, 80, kTreeBillboardDistance - 1};
    const auto nearTree = RenderExtract::extract(world, storage, inputs);
    check(nearTree.opaque.size() == 2 && nearTree.casters.size() == 1,
        "a planted tree needs its mesh and shadow inside the horizontal switch distance");
    storage.clear();
    inputs.worldEye.z = kTreeBillboardDistance;
    const auto farTree = RenderExtract::extract(world, storage, inputs);
    check(farTree.opaque.size() == 1 && farTree.opaque.front().grassLod == GrassLod::DistantWoods &&
        farTree.casters.empty(), "the billboard must replace all distant mesh passes");
    storage.clear();
    world.grassReady = false;
    const auto fallback = RenderExtract::extract(world, storage, inputs);
    check(fallback.opaque.size() == 1 && !fallback.opaque.front().grassLod && fallback.casters.size() == 1,
        "a missing woods layer must keep the tree mesh");
}

struct Harness {
    std::string order;
    std::optional<PresentStatus> skip;
    bool loading = false, fail = false;
    void beforeFrame() { order += 'b'; }
    auto acquireFrame(FrameTicket& ticket) { order += 'a'; ticket.imageIndex = 3; return skip; }
    bool prepareCapture() { order += 'c'; return true; }
    bool loadingFrame() { return loading; }
    void buildSceneLoadingFrame() { order += 'l'; }
    bool buildImGuiFrame() { order += 'i'; return true; }
    FrameTiming frameTiming() { return FrameTiming::sample(2, 0, {}); }
    void simulateFrame(FrameTiming t, bool hover, FrameStorage&) {
        check(hover && t.delta == 0.1f && t.transitionDelta == 2, "interactive time");
        order += 's';
    }
    RenderPacket extractFrame(FrameTiming, bool, FrameStorage& storage) {
        order += 'e';
        return RenderExtract::extract({}, storage);
    }
    PresentStatus submitFrame(FrameTicket&& ticket, const RenderPacket& packet) {
        check(ticket.imageIndex == 3 && ticket.capture && loading == packet.loading, "ticket");
        order += 'p';
        if (fail) throw std::logic_error("record failed");
        return PresentStatus::Suboptimal;
    }
    void abandonFrame() { order += 'x'; }
};

void scheduling() {
    FrameCoordinator coordinator;
    Harness h;
    for (auto skip : {PresentStatus::OutOfDate, PresentStatus::Suspended}) {
        h.skip = skip;
        check(!wasPresented(coordinator.run(h, h)) && h.order == "ba", "skip before simulation");
        h.order.clear();
    }
    h.skip.reset();
    h.loading = true;
    check(wasPresented(coordinator.run(h, h)) && h.order == "baclp", "loading frame");
    h = {};
    check(wasPresented(coordinator.run(h, h)) && h.order == "bacisep", "normal frame");
    h = {};
    h.fail = true;
    try { coordinator.run(h, h); } catch (const std::logic_error&) {}
    check(h.order == "bacisepx", "abandon failed frame");
    for (float time : {0.0f, 1.0f, 1.01f}) {
        int steps = 0, skins = 0;
        float end = -1;
        FrameTiming::sample(90, 0, time).advance([&](float t, float dt) {
            ++steps;
            end = t;
            check(dt <= 1.0f / 30.0f, "fixed step");
        }, [&](float t) {
            ++skins;
            check(t == time && std::abs(end - time) < 1e-5f, "final pose");
        });
        check(steps >= 1 && skins == 1, "one skin pass");
    }
}
} // namespace

int main() {
    backendProtocol();
    inheritedMaterials();
    visibility();
    extraction();
    forestBillboards();
    scheduling();
}
