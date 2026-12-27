#include "vulkcore/Renderer/Renderer.hpp"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace fs = std::filesystem;

// Run explicitly on a machine with a Vulkan surface. Never save into the input scene.
int main(int argc, char** argv) {
    if (argc != 3 || !glfwInit()) return 1;
    int result = 0;
    try {
        const fs::path input = fs::absolute(argv[1]);
        const fs::path output = fs::absolute(argv[2]);
        if (!fs::create_directories(output)) throw std::runtime_error("Expected a new output directory");
        const auto saved = output / input.filename();
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        std::unique_ptr<GLFWwindow, decltype(&glfwDestroyWindow)> window(
            glfwCreateWindow(1280, 720, "Scene round trip", nullptr, nullptr), glfwDestroyWindow);
        if (!window) throw std::runtime_error("Cannot create window");
        {
            VulkCore::Renderer renderer(window.get(), input, true);
            if (!renderer.saveSceneResource(saved)) throw std::runtime_error("Save failed");
        }
        {
            VulkCore::Renderer renderer(window.get(), saved, true);
            renderer.captureTransitionFrame(0.5f, 1.0f, output / "reopened.png");
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    glfwTerminate();
    return result;
}
