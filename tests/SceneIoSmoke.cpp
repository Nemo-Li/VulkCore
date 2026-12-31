#include "vulkcore/Scene/SceneSerializer.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <utility>

#if defined(VK_VERSION_1_0) || defined(IMGUI_VERSION)
#error Scene IO must compile without Vulkan and ImGui
#endif

namespace fs = std::filesystem;
using namespace VulkCore;

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

std::string read(const fs::path& path) {
    std::ifstream file(path);
    require(file.is_open(), "missing file");
    return {std::istreambuf_iterator<char>(file), {}};
}

void checkScene(const fs::path& path, bool exported) {
    const auto source = SceneSource::read(path);
    const auto& settings = source.settings;
    require(source.settingsValid, "invalid scene settings");
    require(settings.warnings.empty(), "unexpected scene warnings");
    const auto name = path.filename();
    if (name == "game.scene") {
        unsigned planters = 0;
        for (const auto& [id, patrol] : source.savedPatrols) {
            if (patrol.plantsMushrooms && patrol.enabled && source.characterCapsules.contains(id)) ++planters;
        }
        require(planters == 5, "missing mushroom patrols");
        require(source.mushroomModelPath.filename() == "teemo_mushroom.glb", "missing mushroom model");
        for (const auto& [id, patrol] : source.savedPatrols) {
            if (!patrol.plantsMushrooms) continue;
            const auto model = std::find_if(source.modelReferences.begin(), source.modelReferences.end(),
                [id](const auto& reference) { return reference.rootNodeId == id; });
            require(model != source.modelReferences.end() && model->path.filename() == "teemo.glb",
                    "spore planter model mismatch");
            require(patrol.walkClip == "Run_Base" && patrol.idleClip == "Idle1_Base", "planter clips");
        }
        require(source.characterCapsules.at(1).radius == 2.5f, "missing enemy collider");
        for (const auto& model : source.modelReferences) {
            if (model.path.filename() == "Enemy_Bokoblin.sbfres")
                require(model.rootNodeId && source.characterCapsules.at(*model.rootNodeId).radius == 0.68f,
                    "small camp collider");
        }
        require(source.savedPatrols.contains(1) && source.savedPatrols.at(1).speed == 0.8f,
                "missing enemy patrol");
        require(source.forestSpecies.size() == 3 && source.sceneHasPlayer, "terrain/player mismatch");
        for (const auto& species : source.forestSpecies) {
            require(species.model.filename() == "meadow.yml" && species.group.starts_with("clearing_"),
                "game forest must use reference meadow trees");
        }
        const auto planted = loadScenePlacements(path.parent_path() / source.placementLayoutPath);
        require(planted.size() == 2 && planted.front().model.filename() == "meadow.yml" &&
            planted.front().instances.size() == 3, "game placed trees must use the meadow recipe");
        require(planted.back().model.filename() == "meadow.yml" && planted.back().instances.size() == 1,
            "missing roadside sword target");
        bool sword = false, strike = false;
        for (const auto& effect : settings.pendingRealtimeEffects) {
            if (effect.skillIndex == kPlayerSkillKeys.find('Q'))
                sword = effect.skill.travelSpeed > 0 && std::filesystem::path(effect.path).filename() == "sword-wave.vfx3d";
            if (effect.skillIndex == kPlayerSkillKeys.find('R')) strike = effect.skill.followPlayer;
        }
        require(sword && strike, "missing sword wave Q or player-following R");
    } else if (name == "solid_to_wireframe.scene") {
        require(source.modelReferences.size() == 3 && settings.transition.enabled, "transition mismatch");
        require(!settings.pendingMaterials.empty(), "missing materials");
    } else if (name == "yasuo_high_noon_q3.scene") {
        require(settings.pendingRealtimeEffects.size() == 1 && settings.authored.enabled, "missing effect");
    }
    const auto root = fs::canonical(path.parent_path().parent_path());
    const auto checkPath = [&](const fs::path& resource, bool model) {
        if (!exported && model && !fs::exists(resource)) {
            std::cerr << "Skipping missing model " << resource << '\n';
            return;
        }
        // The source checkout excludes assets/models/local. Packages must be self-contained.
        if (!exported && !fs::exists(resource)) {
            const auto local = resource.lexically_normal().lexically_relative(root / "assets/models/local");
            if (!local.empty() && *local.begin() != "..") return;
        }
        require(fs::exists(resource), "missing scene resource");
        if (exported) {
            const auto relative = fs::canonical(resource).lexically_relative(root);
            require(!relative.empty() && *relative.begin() != "..", "resource outside rawfile");
        }
    };
    std::size_t count = 0;
    rewriteSceneReferences(read(path), [&](SceneReferenceKind kind, const std::string& value) {
        const fs::path asset(std::u8string(value.begin(), value.end()));
        if (exported) require(!asset.is_absolute(), "host path in exported scene");
        const auto resolved = path.parent_path() / asset;
        checkPath(resolved, kind == SceneReferenceKind::Model || kind == SceneReferenceKind::Forest);
        if (kind == SceneReferenceKind::Placement) {
            const auto batches = loadScenePlacements(resolved);
            require(!batches.empty(), "empty placements");
            for (const auto& batch : batches) checkPath(batch.model, true);
        }
        ++count;
        return value;
    });
    require(count > 0, "resource references missing");
    std::cout << path << " checked references=" << count << '\n';
}

void checkDocument(const fs::path& dir) {
    SceneDocument doc;
    doc.mesh.hierarchy.nodeId = 1;
    doc.mesh.additionalNodes.emplace_back().nodeId = 7;
    const auto first = doc.reference(7);
    doc.mesh.additionalNodes.reserve(128);
    require(doc.resolve(first) == &doc.mesh.additionalNodes.front(), "reference invalid after reallocation");
    doc.invalidate(7);
    doc.mesh.additionalNodes.clear();
    doc.mesh.additionalNodes.emplace_back().nodeId = 7;
    const auto second = doc.reference(7);
    require(!doc.resolve(first) && doc.resolve(second), "generation check failed");
    require(std::as_const(doc).resolve(second) == &doc.mesh.additionalNodes.front(), "const lookup failed");
    doc.replaceMesh();
    doc.mesh.hierarchy.nodeId = 7;
    require(!doc.resolve(first) && !doc.resolve(second), "epoch check failed");

    const auto path = dir / "saved.scene";
    doc.mesh.hierarchy.nodeId = 1;
    doc.mesh.hierarchy.transformTranslation = {4, 5, 6};
    doc.models.push_back({1, dir / "quoted space.glb"});
    doc.extraRecords = {"# preserve", "future_property 42"};
    doc.characterCapsules[1] = {1.9f, 0.35f};
    doc.models.push_back({1000001, dir / "sword.glb"});
    doc.staticColliders[1000001] = ColliderType::TriangleMesh;
    doc.models.push_back({2000001, dir / "sword.glb"});
    doc.models.push_back({3000001, dir / "sword.glb"});
    doc.staticColliders[2000001] = ColliderType::Sphere;
    doc.attachments.push_back({1, 1000001, "Grip L", true, {1, 2, 3}, {10, 20, 30}, 0.75f});
    SceneSnapshot snapshot(doc);
    snapshot.resources.gravityNodeIds.push_back(3000001);
    snapshot.hasTerrain = true;
    snapshot.resources.terrainMeadowShading = true;
    snapshot.settings.postProcessEffect = 2;
    snapshot.resources.savedPatrols[1].walkClip = "Walk \"Left\"";
    auto& batch = snapshot.placements.emplace_back();
    batch.model = dir / "tree.sbfres";
    batch.instances.push_back({{1, 2, 3}, 0.75f});
    snapshot.save(path);
    snapshot.save(path);
    const auto resources = SceneSource::read(path);
    require(resources.collisionPath == "saved.collisions.yml" &&
        resources.staticColliders.at(1000001) == ColliderType::TriangleMesh &&
        resources.staticColliders.at(2000001) == ColliderType::Sphere &&
        resources.gravityNodeIds == std::vector<std::uint32_t>{3000001} &&
        read(path).find("node_gravity") == std::string::npos &&
        read(path).find("node_capsule") == std::string::npos, "collision sidecar lost");
    const auto& settings = resources.settings;
    require(resources.settingsValid, "round trip parse failed");
    require(resources.terrainMeadowShading, "lost tiled terrain meadow shading");
    const auto& grip = resources.attachments.at(0);
    require(resources.attachments.size() == 1 && grip.owner == 1 && grip.model == 1000001 &&
        grip.equipped && grip.bone == "Grip L" && grip.translation.z == 3 &&
        grip.rotationDegrees.y == 20 && grip.scale == 0.75f, "attachment round trip");
    require(settings.extraRecords == doc.extraRecords && settings.postProcessEffect == 2, "settings lost");
    require(settings.pendingNodeTransforms.at(0).translation == glm::vec3(4, 5, 6), "transform lost");
    require(resources.characterCapsules.at(1).height == 1.9f &&
            resources.characterCapsules.at(1).radius == 0.35f, "capsule lost");
    require(resources.savedPatrols.at(1).walkClip == "Walk \"Left\"", "escaped text lost");
    require(resources.modelReferences.at(0).path == "quoted space.glb", "model path lost");
    const auto conflict = dir / "conflict.scene";
    std::ofstream(conflict) << read(path) << "node_attachment 1 \"Grip L\" 2000001 1 0 0 0 0 0 0 1\n";
    bool rejected = false;
    try { SceneSource::read(conflict); } catch (const std::runtime_error&) { rejected = true; }
    require(rejected, "duplicate equipped slot accepted");
    const auto layout = dir / resources.placementLayoutPath;
    require(loadScenePlacements(layout).at(0).instances.at(0).yaw == 0.75f, "placement lost");

    // Force final publication to fail after writing the layout.
    const auto blocked = dir / "blocked.scene";
    fs::create_directory(blocked);
    const auto oldLayout = dir / "blocked.placements.yml";
    std::ofstream(oldLayout) << "existing layout";
    const auto oldColliders = dir / "blocked.collisions.yml";
    std::ofstream(oldColliders) << "existing collisions";
    bool failed = false;
    try { snapshot.save(blocked); } catch (const fs::filesystem_error&) { failed = true; }
    require(failed && read(oldLayout) == "existing layout", "layout rollback failed");
    require(read(oldColliders) == "existing collisions", "collision rollback failed");
    const auto original = read(path);
    const auto partial = dir / "partial.scene";
    std::ofstream(partial) << "ambient_intensity 0.75\nunknown  preserve spaces\n"
                           << "camera_position 0 0 0\nsun_present 1\nambient_intensity 0\n";
    const auto patch = SceneSource::read(partial);
    require(!patch.terrainMeadowShading, "legacy terrain must keep its original style");
    require(patch.settingsValid && patch.sceneHasSun && patch.settings.present.cameraPosition &&
            patch.settings.present.ambientLightIntensity && patch.settings.ambientLightIntensity == 0 &&
            !patch.settings.present.ambientLightColor && !patch.settings.present.postProcess &&
            patch.settings.extraRecords == std::vector<std::string>{"unknown  preserve spaces"},
            "missing, explicit zero, repeated or unknown settings were confused");
    const auto invalid = dir / "invalid.scene";
    std::ofstream(invalid) << "node_transform 1 2\n3 4 5 6 7 8\n";
    require(!SceneSource::read(invalid).settingsValid,
            "truncated record consumed the next line");
    doc.models.push_back(doc.models.front());
    failed = false;
    try { snapshot.save(path); } catch (const std::runtime_error&) { failed = true; }
    require(failed && read(path) == original, "duplicate ID replaced scene");
    for (const auto& file : fs::directory_iterator(dir)) {
        require(file.path().string().find(".tmp-") == std::string::npos, "temporary file leaked");
    }
    const std::string text = "skybox 1 \"sky image.png\"\nmaterial 1 \"a\" \"@embedded\"\nunknown \"x\"\n";
    const auto result = rewriteSceneReferences(text, [](SceneReferenceKind, const auto&) { return "new"; });
    require(result == "skybox 1 \"new\"\nmaterial 1 \"a\" \"@embedded\"\nunknown \"x\"\n", "path rewriting");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2) {
            checkScene(fs::absolute(argv[1]), true);
            return 0;
        }
        const auto scenes = fs::path(__FILE__).parent_path().parent_path() / "scenes";
        for (const auto* name : {"game.scene", "solid_to_wireframe.scene", "yasuo_high_noon_q3.scene"})
            checkScene(scenes / name, false);
        const auto dir = fs::temp_directory_path() / ("vulkcore-scene-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(fs::create_directory(dir), "temporary directory unavailable");
        checkDocument(dir);
        fs::remove_all(dir);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
