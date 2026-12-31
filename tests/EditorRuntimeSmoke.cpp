#include "vulkcore/Platform/WindowBindings.hpp"
#include "vulkcore/Renderer/Renderer.hpp"
#include "vulkcore/Scene/SceneSerializer.hpp"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <chrono>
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

void exerciseSkinning(VulkanRenderer& gpu) {
    if (!gpu.frames.context_->graphicsQueueSupportsCompute()) return;
    MeshData mesh;
    mesh.vertices.assign(kRectangleVertices.begin(), kRectangleVertices.end());
    mesh.bindPoseVertices = mesh.skinSourceVertices = mesh.vertices;
    mesh.skeletonBones.resize(6);
    auto& actor = mesh.skeletalAnimationInstances.emplace_back();
    actor.vertexStart = 1;
    actor.vertexCount = 3;
    actor.boneStart = 2;
    actor.boneCount = 4;
    actor.animationCount = 1;
    auto& rigid = mesh.skinSourceVertices[1];
    rigid.boneIndices.x = 2;
    rigid.boneWeights.x = 1;
    rigid.normal = {1, 1, 0};
    auto& blended = mesh.skinSourceVertices[2];
    blended.boneIndices = {2, 3, 4, 5};
    blended.boneWeights = {0.1f, 0.1f, 0.1f, 0.2f};
    mesh.skinSourceVertices[3].position.x = 100;
    mesh.skinSourceVertices[3].boneWeights.x = 1; // Bone 0 belongs to another instance.

    // Substitute a readable destination to verify actual shader output, including
    // untouched attributes and vertices outside the actor's range.
    auto& output = gpu.uploads.candidate.residentVertices;
    gpu.uploads.candidate.vertices.resize(kMaxFramesInFlight);
    output = std::make_unique<Buffer>(*gpu.frames.context_, sizeof(kRectangleVertices),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    output->upload(mesh.vertices.data(), output->size());
    gpu.prepareSkinning(mesh);
    gpu.commitMesh(kRectangleIndices);
    check(gpu.canSkin(actor), "Missing skinning pipeline");
    std::array<SkinMatrix, 4> palette;
    for (unsigned i = 0; i < palette.size(); ++i) {
        palette[i] = {glm::mat4(1), glm::mat4(1)};
        palette[i].position[3].x = float(i + 1);
    }
    palette[0].normal[0].x = 0.5f;
    const SkinningJob job{1, 0};
    RenderPacket packet;
    packet.skinning = {&job, 1};
    packet.skinMatrices = palette;
    const auto cmd = gpu.frames.context_->beginSingleTimeCommands();
    gpu.recordSkinning(cmd, packet);
    VkMemoryBarrier readback{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    readback.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    readback.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
        0, 1, &readback, 0, nullptr, 0, nullptr);
    gpu.frames.context_->endSingleTimeCommands(cmd);
    std::array<Vertex, 4> result{};
    gpu.uploads.residentVertices->download(result.data(), sizeof(result));
    check(result[0].position == mesh.vertices[0].position && result[3].position == mesh.vertices[3].position &&
        result[2].texCoord == blended.texCoord && result[1].position.x == rigid.position.x + 1 &&
        glm::length(result[1].normal - glm::normalize(glm::vec3(0.5f, 1, 0))) < 1e-5f &&
        std::abs(result[2].position.x - blended.position.x - 2.8f) < 1e-5f, "GPU skinning output");
}

void exerciseVertexUploads(GLFWwindow* window) {
    VulkanRenderer gpu;
    gpu.initialize(window);
    exerciseSkinning(gpu);
    const auto mesh = [&](bool local) {
        for (unsigned i = 0; i < kMaxFramesInFlight; ++i)
            gpu.uploadVertexSlot(i, kRectangleVertices, local);
        gpu.commitMesh(kRectangleIndices);
        check(bool(gpu.uploads.residentVertices) == local, "Unexpected vertex memory path");
    };
    mesh(true);
    check(!gpu.uploads.vertexBuffers_.front(), "Static mesh retained full staging");

    // Write vertex 3 before 0 and 1, leave 2 untouched and overwrite 0.
    const std::span vertices{kRectangleVertices};
    const std::array patches{
        VertexPatch{VertexTarget::Scene, 3, vertices.first(1)},
        VertexPatch{VertexTarget::Scene, 0, vertices.first(1)},
        VertexPatch{VertexTarget::Scene, 1, vertices.last(1)},
        VertexPatch{VertexTarget::Scene, 0, vertices.subspan(2, 1)},
        VertexPatch{VertexTarget::Scene, 4, {}}
    };
    RenderPacket packet;
    packet.patches = patches;
    gpu.uploadFrame(packet);
    const auto& copies = gpu.uploads.vertexCopies;
    check(copies.size() == 2 && copies[0].dstOffset == 0 && copies[0].size == 2 * sizeof(Vertex) &&
        copies[1].srcOffset == 2 * sizeof(Vertex) && copies[1].dstOffset == 3 * sizeof(Vertex) &&
        copies[1].size == sizeof(Vertex), "Sparse vertex copy ranges");
    std::array<Vertex, 3> packed{};
    gpu.uploads.vertexBuffers_.front()->download(packed.data(), sizeof(packed));
    check(packed[0].position == vertices[2].position && packed[1].position == vertices[3].position &&
        packed[2].position == vertices[0].position, "Packed patch order");
    const auto commands = gpu.frames.context_->beginSingleTimeCommands();
    gpu.recordVertexUpdates(commands);
    gpu.frames.context_->endSingleTimeCommands(commands);
    gpu.uploadFrame({});
    check(copies.empty(), "Stale vertex copies on a static frame");

    mesh(false);
    gpu.uploadFrame(packet);
    std::array<Vertex, 4> host{};
    gpu.uploads.vertexBuffers_.front()->download(host.data(), sizeof(host));
    check(copies.empty() && host[0].position == packed[0].position && host[1].position == packed[1].position &&
        host[2].position == vertices[2].position && host[3].position == packed[2].position, "Host vertex fallback");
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
    exerciseVertexUploads(window);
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
    {
        const auto path = out / "pick.scene";
        std::ofstream(out / "pick.obj") << "v -1 -1 0\nv 1 -1 0\nv 0 1 0\nf 1 2 3\n";
        std::ofstream(out / "pick.collisions.yml") << "1: {type: TriangleMesh}\n";
        std::ofstream(path) << "scene_collisions \"pick.collisions.yml\"\nmodel_resource_path \"pick.obj\" 1\nplayer_present 0\n"
            "camera_position 0 0 5\nauthored_view 0 0 0 0 1 0 45 1\ncamera_orbit -25 75\n";
        Renderer renderer(window, path);
        WindowBindings bindings(window, renderer, WindowBindings::Drop::Editor);
        auto& editor = renderer.desktopEditor();
        editor.activateTool(Tool::SelectTransform);
        const auto frame = [&] { check(renderer.drawFrame(), "Model interaction frame failed"); };
        frame();
        frame();
        const auto cursor = glfwSetCursorPosCallback(window, nullptr);
        const auto button = glfwSetMouseButtonCallback(window, nullptr);
        const auto scroll = glfwSetScrollCallback(window, nullptr);
        glfwSetCursorPosCallback(window, cursor);
        glfwSetMouseButtonCallback(window, button);
        glfwSetScrollCallback(window, scroll);
        check(cursor && button && scroll, "Missing editor mouse callbacks");
        editor.clearSelection();
        // This point lies above the triangle until the scene camera zooms in.
        cursor(window, 640, 135);
        frame();
        scroll(window, 0, 5);
        frame();
        button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
        frame();
        check(editor.selection() && editor.selection()->transformScaleFactor == 1.f &&
            !editor.scene().dirty(), "Scene zoom changed the model or missed the triangle");
        button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
        frame();
        editor.clearSelection();
        scroll(window, 0, -5);
        frame();
        cursor(window, 640, 360);
        frame();
        button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
        frame();
        check(editor.selection() && editor.selection()->nodeId == 1, "Viewport pick failed");
        button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
        frame();
        check(editor.scene().collider(1).type == ColliderType::TriangleMesh, "Missing mesh collider");
        // The Show Collider toggle changes the editor overlay only.
        cursor(window, 945, 236);
        frame();
        button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
        frame();
        button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
        frame();
        check(!editor.scene().dirty(), "Collider overlay marked scene dirty");
        renderer.captureTransitionFrame(0.5f, 1, out / "collider.png");
        const auto dragAxis = [&](int axis, int x, int y, int dx, int dy) {
            const auto start = editor.selection()->transformTranslation;
            cursor(window, x, y);
            frame();
            button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
            frame();
            cursor(window, x + dx, y + dy);
            frame();
            check(editor.selection() != nullptr, "Axis press lost selection");
            const auto delta = editor.selection()->transformTranslation - start;
            check(delta[axis] > 0 && delta[(axis + 1) % 3] == 0 && delta[(axis + 2) % 3] == 0,
                "Axis drag was not constrained");
            cursor(window, x, y);
            frame();
            button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
            frame();
        };
        dragAxis(0, 690, 360, 25, 13);
        dragAxis(1, 640, 310, 13, -25);
        dragAxis(2, 605, 395, -20, 30);
        cursor(window, 640, 360);
        frame();
        button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
        frame();
        const auto before = editor.selection()->transformTranslation;
        cursor(window, 700, 360);
        frame();
        button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
        frame();
        check(editor.selection()->transformTranslation.x > before.x && editor.scene().dirty(), "Drag failed");
        const float scale = editor.selection()->transformScaleFactor;
        scroll(window, 0, 1);
        frame();
        check(editor.selection()->transformScaleFactor > scale, "Wheel scale failed");
        cursor(window, 300, 160);
        frame();
        button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
        frame();
        cursor(window, 360, 180);
        frame();
        button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
        frame();
        check(editor.selection() != nullptr, "Orbit lost selection");
        button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
        frame();
        button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
        frame();
        check(!editor.selection(), "Empty click did not clear selection");
        std::cout << "Viewport pick, XYZ drag, free drag, wheel, orbit and deselection passed\n";
    }
    const auto scene = out / "input.scene";
    const auto saved = out / "edited.scene";
    const auto mesh = out / "enemy_triangle.obj";
    // A terrain without a road layout exposes the brush in the existing editor.
    std::ofstream(scene) << "# VulkCore scene\nterrain_resource \"" << terrain.generic_string()
        << "\"\nplayer_present 1\nplayer_spawn_position -180 129.4 420\nsun_present 0\n";
    std::ofstream(mesh) << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    {
        Renderer renderer(window, {});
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
        // Exercise the player minimap upload while the editor presents loading frames.
        renderer.queueStartupScene(scene);
        frame();
        check(renderer.loadingScene(), "Terrain did not enter incremental loading");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(2);
        while (renderer.loadingScene() && std::chrono::steady_clock::now() < deadline) frame();
        check(!renderer.loadingScene() && !renderer.sceneLoadFailed() &&
            fs::equivalent(session.document().path, scene), "Incremental terrain load failed");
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
        const auto movePreview = glfwSetCursorPosCallback(window, nullptr);
        const auto pressPreview = glfwSetMouseButtonCallback(window, nullptr);
        glfwSetCursorPosCallback(window, movePreview);
        glfwSetMouseButtonCallback(window, pressPreview);
        check(movePreview && pressPreview, "Missing preview mouse callbacks");
        movePreview(window, 840, 550);
        frame();
        pressPreview(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
        frame();
        movePreview(window, 525, 550);
        frame();
        renderer.captureTransitionFrame(0.5f, 1, out / "preview-side.png");
        movePreview(window, 212, 550);
        frame();
        pressPreview(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
        frame();
        renderer.captureTransitionFrame(0.5f, 1, out / "preview-back.png");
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
