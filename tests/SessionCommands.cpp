#include "vulkcore/Editor/BrowserModel.hpp"
#include "vulkcore/Editor/EditorSession.hpp"
#include "vulkcore/Editor/ModelPicking.hpp"

#if defined(VK_VERSION_1_0) || defined(IMGUI_VERSION)
#error Session commands must compile without Vulkan and ImGui
#endif

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace VulkCore;
namespace fs = std::filesystem;

void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

MeshData tree() {
    MeshData mesh;
    auto& enemy = mesh.hierarchy.children.emplace_back();
    enemy.nodeId = 1;
    enemy.hasBounds = true;
    enemy.boundsMinimum = glm::vec3(-1);
    enemy.boundsMaximum = glm::vec3(1);
    enemy.meshPartIndices.push_back(2);
    enemy.children.emplace_back().nodeId = 2;
    mesh.additionalNodes.emplace_back().nodeId = kTerrainSceneNodeId;
    return mesh;
}

void picking() {
    SceneDocument scene;
    auto& mesh = scene.mesh;
    mesh.vertices.resize(3);
    mesh.vertices[0].position = {-1, -1, 0};
    mesh.vertices[1].position = {1, -1, 0};
    mesh.vertices[2].position = {0, 1, 0};
    mesh.indices = {0, 1, 2};
    mesh.parts.push_back({0, 3});
    for (unsigned id : {1u, 3u}) {
        scene.models.push_back({id});
        auto& root = mesh.hierarchy.children.emplace_back();
        root.nodeId = id;
        auto& child = root.children.emplace_back();
        child.nodeId = id + 1;
        child.meshPartIndices.push_back(0);
    }
    const auto pick = [&](float x, float limit, unsigned hidden = 0) {
        return pickModel(scene, {x, 0, 10}, {0, 0, -1}, limit,
            [&](auto id) { return id != hidden; }, [](auto id) {
                glm::mat4 transform(1);
                transform[3].z = id == 4 ? 6.f : 3.f;
                transform[2].z = id == 4 ? 0.25f : 2.f;
                return transform;
            });
    };
    const auto hit = pick(0, 20);
    check(hit && hit->root == 3 && hit->point.z == 6, "nearest scaled child selects model");
    check(!pick(0.9f, 20) && !pick(0, 3), "triangle miss and terrain occlusion");
    const auto behind = pick(0, 20, 4);
    check(behind && behind->root == 1, "hidden mesh blocked selection");
    const auto point = dragPoint({0, 4, 0}, {1, -1, 2}, {0, 2, 0}, {0, 1, 0});
    check(point && *point == glm::vec3(2, 2, 4), "drag plane through grab point");
    check(!dragPoint({0, 4, 0}, {1, 0, 0}, {}, {0, 1, 0}), "parallel drag ray");
}

void commands() {
    SceneSession session;
    EditorSession editor;
    session.replaceMesh(tree());
    const auto ref = session.document().reference(1);
    const auto child = session.document().reference(2);
    check(!editor.select(session, ref, 3) && editor.select(session, ref, 2), "part selection");
    check(!session.dirty(), "select marked dirty");
    DropContext drop;
    drop.target = {5, 0, 3};
    drop.height = [](glm::vec2) { return 4.0f; };
    {
        SceneSession bokoblin;
        bokoblin.replaceMesh(tree());
        const auto root = bokoblin.document().reference(1);
        const auto defaults = fs::path(__FILE__).parent_path().parent_path() / "assets/collider-defaults.yml";
        drop.defaults = readImportDefaults(defaults, "Enemy_Bokoblin.sbfres");
        check(bokoblin.placeImportedNode(root, "enemies/bokoblin/Enemy_Bokoblin.sbfres", drop), "Bokoblin drop");
        const auto capsule = bokoblin.document().characterCapsules.at(1);
        const auto& camp = bokoblin.document().patrols.at(1);
        check(camp.offset == glm::vec2(0) && camp.idleClip == "Dance_Loop", "Bokoblin camp defaults");
        check(capsule.height == 2.4f && capsule.radius == 0.68f && bokoblin.document().patrols.contains(1) &&
            !bokoblin.usesGravity(1) && bokoblin.collider(1).type == ColliderType::Character &&
            bokoblin.node(root)->transformTranslation.y == 5, "Bokoblin collider setup");
        bokoblin.removeSubtree(root);
        check(bokoblin.document().characterCapsules.empty(), "Bokoblin collider cleanup");
    }
    {
        SceneSession cave;
        cave.replaceMesh(tree());
        const auto root = cave.document().reference(1);
        drop.defaults = {{ColliderType::TriangleMesh}};
        check(cave.placeImportedNode(root, "arbitrary.obj", drop), "mesh drop");
        check(cave.collider(1).type == ColliderType::TriangleMesh && !cave.usesGravity(1) &&
            cave.node(root)->transformTranslation.y == 5, "mesh collision setup");
        check(cave.setCollider(root, {ColliderType::GravityBox}) && cave.document().staticColliders.empty(),
            "old mesh survived gravity switch");
        check(cave.setCollider(root, {ColliderType::Sphere}) && !cave.usesGravity(1), "stale gravity body");
        cave.removeSubtree(root);
        check(cave.document().staticColliders.empty(), "mesh collision cleanup");
        drop.defaults = {};
    }
    check(session.placeImportedNode(ref, "Enemy_guard.obj", drop), "drop");
    check(session.usesGravity(1) && session.document().patrols.contains(1) &&
        session.node(ref)->transformTranslation == glm::vec3(5, 5.75f, 3), "drop height");
    session.request(SceneChange::Close);
    check(session.needsConfirmation() && !session.takeRequest(), "discarded unsaved work");
    session.request(SceneChange::None);
    check(session.dirty() && editor.selectedNode_ == ref, "cancel changed selection");
    session.request(SceneChange::Open, "second.scene");
    session.confirmDiscard();
    const auto next = session.takeRequest();
    check(next && next->path == "second.scene" && !session.takeRequest(), "request consumed twice");
    session.markSaved();
    check(!session.dirty(), "save");
    editor.queueRemoval();
    auto remove = [&](NodeRef target) { return !session.removeSubtree(target).empty(); };
    check(editor.flushRemoval(session, remove) && !editor.selectedNode_ && session.dirty(), "delete");
    check(!session.node(child) && !session.node(ref) && !session.usesGravity(1) &&
        session.document().patrols.empty(), "subtree cleanup");
    check(!remove(session.document().reference(0)) &&
        !remove(session.document().reference(kTerrainSceneNodeId)), "protected root or terrain removed");
    session.replaceMesh(tree());
    const auto replacement = session.document().reference(1);
    check(editor.select(session, replacement), "reselect");
    editor.queueRemoval();
    session.replaceMesh(tree());
    check(!editor.flushRemoval(session, remove) && session.node(1), "stale deletion");
    check(!session.editNode(ref, [](auto&) { return true; }) && !session.dirty(), "stale edit");
    check(session.editNode(session.document().reference(1), [](auto& node) {
        node.transformScaleFactor = 2;
        return true;
    }) && session.node(1)->transformScaleFactor == 2, "inspector edit");
    const auto rev = session.revision();
    check(!session.paintRoad(RoadSurface::Mud, -1, {}, false) && rev == session.revision(), "bad brush");
    check(session.paintRoad(RoadSurface::Stone, 2, {1, 1}, false) &&
        session.paintRoad(RoadSurface::Erase, 2, {2, 1}, false), "road editing");
    PlacementBatch batch;
    batch.instances.push_back({{2, 3, 4}, 0});
    check(session.addPlacement(batch, 0) && session.moveInstance(0, 0, {5, 4, 3}) &&
        session.placements().front().layout.center == glm::vec2(5, 3), "move instance");
    check(!session.moveInstance(0, 1, {}) && session.removePlacement(0) && !session.removePlacement(0),
        "remove placement");
}

void browser() {
    const auto root = fs::current_path() / ("browser-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    check(fs::create_directory(root), "temporary folder");
    BrowserModel model;
    model.initialize(root / "resources");
    model.createFolder("models");
    bool rejected = false;
    try { model.createFolder("../escape"); } catch (const std::runtime_error&) { rejected = true; }
    check(rejected, "invalid folder");
    const auto file = root / "test.obj";
    std::ofstream(file) << "original";
    std::vector<fs::path> paths{file};
    model.dropZones.push_back({model.root, 0, 0, 10, 10});
    check(!model.queueDrop(paths, 10, 5) && model.queueDrop(paths, 5, 5), "drop zone");
    model.transferFiles();
    const auto copy = model.root / file.filename();
    check(fs::exists(copy) && model.entries.size() == 2 && model.entries[0].directory, "import or sorting");
    std::ofstream(file) << "replacement";
    model.transfers.push_back({file, model.root, false});
    model.transferFiles();
    std::string contents;
    std::ifstream(copy) >> contents;
    check(contents == "original", "overwrote existing file");
    model.transfers.push_back({copy, model.root / "models", true});
    model.transferFiles();
    model.directory = model.root / "models";
    model.scan();
    model.selected = model.directory / file.filename();
    check(!fs::exists(copy) && fs::exists(model.selected), "move");
    model.pendingTrash = file;
    check(!model.trash([](const auto&) {}) && fs::exists(file), "trash outside resources");
    model.pendingTrash = model.selected;
    check(model.trash([&](const auto& item) { fs::rename(item, root / "trash"); }) &&
        model.selected.empty() && model.reloadPreview, "trash selection");
    fs::remove_all(root);
}
} // namespace

int main() {
    try {
        picking();
        commands();
        browser();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
