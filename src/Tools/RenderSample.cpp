#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <iostream>
#include <stdexcept>

using namespace VulkCore;

static void render(GLFWwindow* window, const char* output) {
    VulkanRenderer gpu;
    gpu.hooks.overlay = [](VkCommandBuffer) {};
    gpu.hooks.beforeResize = [] {};
    gpu.hooks.afterResize = [&](std::uint32_t) { gpu.updateSceneTextureDescriptors(); };
    gpu.initialize(window);
    for (unsigned i = 0; i < kMaxFramesInFlight; ++i) gpu.uploadVertexSlot(i, kRectangleVertices);
    gpu.commitMesh(kRectangleIndices);
    gpu.createUniformBuffers();
    std::array<MaterialData, 1> materials{};
    materials.front().doubleSided = true;
    materials.front().baseColor = {0.05f, 0.7f, 0.9f, 1};
    gpu.createDescriptorPool(materials.size(), 0);
    gpu.createDescriptorSets(materials);
    gpu.frames.createCommandBuffers();
    gpu.frames.createSyncObjects();

    const std::array parts{MeshPart{0, 6, 0, 1}};
    RenderWorldView world{};
    world.parts = parts;
    world.materials = materials;
    FrameStorage storage;
    RenderPacket inputs;
    inputs.clipFromScene = glm::mat4(1);
    inputs.camera.viewport = {640, 360, 1.f / 640, 1.f / 360};
    inputs.camera.cameraPosition = {0, 0, 2, 1};
    inputs.camera.ambientLight = glm::vec4(1);
    auto packet = RenderExtract::extract(world, storage, inputs);
    if (packet.opaque.size() != 1) throw std::runtime_error("Missing rectangle");
    FrameTicket ticket;
    if (gpu.frames.acquire(ticket)) throw std::runtime_error("Surface unavailable");
    ticket.capture = true;
    gpu.options.output = output;
    gpu.prepareReadback(false);
    if (!wasPresented(gpu.submitFrame(ticket, packet, gpu.plan(packet, true))))
        throw std::runtime_error("Presentation failed");
}

int main(int argc, char** argv) {
    if (!glfwInit()) return 1;
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    int result = 0;
    try {
        std::unique_ptr<GLFWwindow, decltype(&glfwDestroyWindow)> window(
            glfwCreateWindow(640, 360, "Render sample", nullptr, nullptr), glfwDestroyWindow);
        if (!window) throw std::runtime_error("Window creation failed");
        render(window.get(), argc > 1 ? argv[1] : "sample.png");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    glfwTerminate();
    return result;
}
