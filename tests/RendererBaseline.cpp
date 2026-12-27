#include "vulkcore/Renderer/Renderer.hpp"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>

// Opt-in GPU benchmark. Time the entire frame including waits and presentation.
int main(int argc, char** argv) {
    if (argc != 2 || !glfwInit()) return 1;
    int result = 0;
    try {
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        std::unique_ptr<GLFWwindow, decltype(&glfwDestroyWindow)> window(
            glfwCreateWindow(1280, 720, "Renderer baseline", nullptr, nullptr), glfwDestroyWindow);
        if (!window) throw std::runtime_error("Window creation failed");
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        VulkCore::Renderer renderer(window.get(), argv[1], true);
        std::cout << "LoadMs=" << std::chrono::duration<double, std::milli>(Clock::now() - start).count() << '\n';
        for (int run = 0; run < 3; ++run) {
            std::array<double, 600> times{};
            for (int i = -120; i < static_cast<int>(times.size()); ++i) {
                glfwPollEvents();
                const auto begin = Clock::now();
                if (!renderer.drawFrame()) throw std::runtime_error("Frame not presented");
                if (i >= 0) times[i] = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
            }
            std::sort(times.begin(), times.end());
            std::cout << "FrameP95Ms=" << times[569] << '\n';
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        result = 1;
    }
    glfwTerminate();
    return result;
}
