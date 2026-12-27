#include "vulkcore/Runtime/FrameCoordinator.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <stdexcept>

using namespace VulkCore;

namespace {
void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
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
    check(packet.particles.front().nodeId == 7 && packet.particleVertices.data() == &vertex, "particle batch");
    storage.clear();
    const auto empty = RenderExtract::extract({}, storage);
    check(empty.opaque.empty() && empty.patches.empty() && !empty.preview && empty.particles.empty(), "frame lifetime");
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
    extraction();
    scheduling();
}
