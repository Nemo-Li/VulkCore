#include "vulkcore/Platform/WindowBindings.hpp"
#include "vulkcore/Renderer/Renderer.hpp"
#include "vulkcore/Scene/SceneSerializer.hpp"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <fstream>
#include <sstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace VulkCore;

void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

// Reuse only resident geometry and material slots. Supply independent visibility,
// camera, transform and dynamic vertices without ticking the scene simulation.
struct SyntheticWorld {
    std::vector<MaterialData> materials;
    MeshPart triangle;
    Vertex vertex;
    FrameTiming frameTiming() const { return FrameTiming::sample(0, 0, {}); }
    void simulateFrame(FrameTiming, bool, FrameStorage& storage) {
        storage.patches.push_back({VertexTarget::Scene, 0, {&vertex, 1}});
    }
    RenderPacket extractFrame(FrameTiming, bool, FrameStorage& storage) {
        RenderWorldView world;
        world.parts = {&triangle, 1};
        world.materials = materials;
        RenderPacket inputs;
        inputs.clipFromScene = glm::mat4(1);
        inputs.camera.viewport = {1280, 720, 1.0f / 1280, 1.0f / 720};
        const auto packet = RenderExtract::extract(world, storage, inputs);
        check(packet.opaque.size() + packet.transparent.size() == 1, "Synthetic draw missing");
        return packet;
    }
};

void exercise(GLFWwindow* window, const fs::path& out, const fs::path& terrain, const fs::path& model) {
    using Tool = DesktopEditor::SceneEditTool;
    check(fs::create_directories(out), "Choose a new output directory");
    {
        const auto effect = terrain.parent_path().parent_path() / "scenes/yasuo_high_noon_q3.scene";
        Renderer renderer(window, effect, true);
        WindowBindings bindings(window, renderer);
        const auto resize = [&](int width, int height) {
            const auto generation = renderer.swapchainGeneration();
            glfwSetWindowSize(window, width, height);
            for (int i = 0; i < 20 && renderer.swapchainGeneration() == generation; ++i) {
                glfwPollEvents();
                renderer.drawFrame();
            }
            check(renderer.swapchainGeneration() > generation, "Resize did not rebuild the swapchain");
            check(renderer.drawFrame(), "No presentation after resize");
        };
        resize(960, 540);
        renderer.captureTransitionFrame(0.5f, 1, out / "resized.png");
        resize(1280, 720);
        const auto previous = renderer.desktopEditor().scene().document().path;
        renderer.queueStartupScene(out / "missing.scene");
        check(renderer.drawFrame() && renderer.loadingScene(), "Missing loading frame");
        renderer.notifyResize();
        check(renderer.drawFrame() && !renderer.loadingScene() && renderer.sceneLoadFailed(),
            "Failed load did not exit loading");
        check(renderer.desktopEditor().scene().document().path == previous, "Preparation failure changed scene");
        renderer.captureTransitionFrame(0.5f, 1, out / "recovered.png");
        renderer.queueStartupScene(effect);
        check(renderer.drawFrame() && renderer.loadingScene(), "Cannot retry after failure");
        for (int i = 0; i < 600 && renderer.loadingScene(); ++i) {
            if (i == 3) renderer.notifyResize();
            renderer.drawFrame();
        }
        check(!renderer.loadingScene() && !renderer.sceneLoadFailed(), "Incremental load failed");
        renderer.captureTransitionFrame(0.5f, 1, out / "reloaded.png");
        std::cout << "Swapchain resize, loading failure and retry passed\n";
    }
    if (model.empty()) return;
    const auto scene = out / "input.scene";
    const auto saved = out / "edited.scene";
    const auto mesh = out / "enemy_triangle.obj";
    // A terrain without a road layout exposes the brush in the existing editor.
    std::ofstream(scene) << "# VulkCore scene\nterrain_resource \"" << terrain.generic_string()
        << "\"\nplayer_present 1\nplayer_spawn_position -180 129.4 420\nsun_present 0\n";
    std::ofstream(mesh) << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    {
        Renderer renderer(window, scene);
        WindowBindings bindings(window, renderer, WindowBindings::Drop::Editor);
        const auto resources = out / "resources";
        const auto textures = resources / "tex";
        fs::create_directories(textures);
        for (const auto* slot : {"diffuse", "normal", "specular"}) {
            fs::copy_file(terrain.parent_path() / "textures/smaa/search.png",
                textures / (std::string("DefaultMaterial-") + slot + ".png"));
        }
        const auto preview = resources / model.filename();
        fs::copy_file(model, preview);
        renderer.desktopEditor().initializeResourceBrowser(resources);
        auto& editor = renderer.desktopEditor();
        const auto& session = editor.scene();
        const auto frame = [&] {
            glfwPollEvents();
            check(renderer.drawFrame(), "Failed to present an editor frame");
        };
        frame();
        editor.selectResource(preview);
        frame();
        check(editor.resourcePreviewVisible(), "Resource preview missing");
        const auto generation = renderer.swapchainGeneration();
        renderer.notifyResize();
        frame();
        frame();
        check(renderer.swapchainGeneration() > generation && editor.resourcePreviewVisible(),
            "Preview target missing after swapchain recreation");
        renderer.captureTransitionFrame(0.5f, 1, out / "preview.png");
        editor.selectResource({});
        frame();
        check(!editor.resourcePreviewVisible(), "Stale resource preview");
        editor.activateTool(Tool::SelectTransform);
        frame();
        renderer.desktopEditor().queueEditorDrop({mesh}, 110, 590); // Resource files child at 1280 x 720.
        frame();
        const auto imported = resources / mesh.filename();
        check(fs::exists(imported) && fs::exists(mesh) && !session.dirty(), "Resource browser import");
        editor.queueModelDrop(imported);
        frame();
        check(editor.selection() && session.dirty(), "Drop did not select the imported model");
        const auto ref = *editor.selectedNode_;
        check(session.document().patrols.contains(ref.nodeId) && session.usesGravity(ref.nodeId),
            "Dropped enemy missing patrol or gravity");
        check(renderer.saveSceneResource(out / "imported.scene") && !session.dirty(), "Save revision");
        editor.queueRemoval();
        frame();
        check(!editor.selection() && !session.node(ref) && session.dirty(), "Queued deletion failed");
        const auto blocked = out / "blocked";
        std::ofstream(blocked) << "file";
        check(!renderer.saveSceneResource(blocked / "fail.scene") && session.dirty(), "Failed save lost edits");
        editor.activateTool(Tool::RoadBrush);
        frame();
        check(editor.paintRoad({-180, 420}, false) && editor.paintRoad({-175, 420}, true), "Road stroke");
        frame();
        editor.activateTool(Tool::PlaceModels);
        frame();
        const auto area = editor.viewport();
        const double x = (area.x + area.z) * 0.5;
        const double y = area.y * 0.25 + area.w * 0.75;
        renderer.desktopEditor().queueEditorDrop({model}, x, y);
        frame(); // Resolve the drop against the current terrain camera.
        frame(); // Import before recording the next frame.
        check(session.placements().size() == 1 && !session.placements().front().layout.instances.empty(),
            "No placement after terrain drop");
        check(renderer.saveSceneResource(saved) && !session.dirty(), "Edited scene save");
        std::cout << "Editor drop, selection, deletion, save failure, road and placement passed\n";
    }
    {
        Renderer renderer(window, saved);
        const auto& session = renderer.desktopEditor().scene();
        check(session.document().models.empty() ||
            std::all_of(session.document().models.begin(), session.document().models.end(),
                [](const auto& resource) { return resource.playerModel; }), "Deleted model reappeared");
        std::ostringstream roads;
        session.roads().writeStrokes(roads);
        check(!roads.str().empty() && session.placements().size() == 1 &&
            !session.placements().front().layout.instances.empty(), "Terrain edits lost on reopen");
        renderer.captureTransitionFrame(0.5f, 1, out / "edited.png");
    }
    {
        Renderer viewer(window, {}, false, {}, Renderer::Mode::ModelViewer);
        check(glfwGetWindowUserPointer(window) == nullptr, "Stale window binding");
        WindowBindings bindings(window, viewer, WindowBindings::Drop::Viewer);
        const auto drop = glfwSetDropCallback(window, nullptr);
        check(drop != nullptr, "Missing viewer drop callback");
        glfwSetDropCallback(window, drop);
        const auto utf8 = model.u8string();
        const char* filename = reinterpret_cast<const char*>(utf8.c_str());
        drop(window, 1, &filename);
        check(viewer.drawFrame() && !viewer.desktopEditor().scene().document().mesh.hierarchy.children.empty(),
            "Viewer import failed");
        viewer.captureTransitionFrame(0.5f, 1, out / "viewer.png");
        const auto& resident = viewer.desktopEditor().scene().document().mesh;
        SyntheticWorld source{resident.materials, resident.parts.at(0), resident.vertices.at(0)};
        check(source.triangle.indexCount >= 3, "Missing resident triangle");
        source.triangle.indexCount = 3;
        FrameCoordinator coordinator;
        check(wasPresented(coordinator.run(viewer, source)), "Synthetic world presentation failed");
        std::cout << "Resource preview, viewer drop and synthetic Vulkan frame passed\n";
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 4 || !glfwInit()) return 1;
    int result = 0;
    try {
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        std::unique_ptr<GLFWwindow, decltype(&glfwDestroyWindow)> window(
            glfwCreateWindow(1280, 720, "Editor regression", nullptr, nullptr), glfwDestroyWindow);
        check(window != nullptr, "Window creation failed");
        exercise(window.get(), fs::absolute(argv[1]), fs::canonical(argv[2]), std::string_view(argv[3]) == "--resize-only" ? fs::path{} : fs::canonical(argv[3]));
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    glfwTerminate();
    return result;
}
