#include "vulkcore/Renderer/Renderer.hpp"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>

// Opt-in GPU benchmark. Time the entire frame including waits and presentation.
int main(int argc, char** argv) {
    const bool stages = argc == 3 && std::string_view(argv[2]) == "--stages";
    if ((argc != 2 && !stages) || !glfwInit()) return 1;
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
        const auto* metrics = stages ? &renderer.enableFrameMetrics() : nullptr;
        for (int run = 0; run < 3; ++run) {
            std::array<double, 600> times{}, simulation{}, extract{}, record{}, bytes{}, gpu{};
            for (int i = -120; i < static_cast<int>(times.size()); ++i) {
                glfwPollEvents();
                const auto begin = Clock::now();
                if (!renderer.drawFrame()) throw std::runtime_error("Frame not presented");
                if (i < 0) continue;
                times[i] = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
                if (!metrics) continue;
                simulation[i] = metrics->simulationMs;
                extract[i] = metrics->extractMs;
                record[i] = metrics->recordMs;
                bytes[i] = static_cast<double>(metrics->uploadBytes);
                gpu[i] = metrics->gpuMs.value_or(-1);
            }
            const auto report = [](const char* label, auto& samples) {
                std::sort(samples.begin(), samples.end());
                std::cout << label << '=' << samples[569] << '\n';
            };
            report("FrameP95Ms", times);
            if (!metrics) continue;
            report("SimulationP95Ms", simulation);
            report("ExtractP95Ms", extract);
            report("RecordP95Ms", record);
            report("UploadP95Bytes", bytes);
            if (gpu.front() >= 0) report("GpuP95Ms", gpu);
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        result = 1;
    }
    glfwTerminate();
    return result;
}
