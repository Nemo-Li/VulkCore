#pragma once

#include <filesystem>
#include <memory>

struct GLFWwindow;

namespace VulkCore {

class Renderer;

class Application {
public:
    explicit Application(
        std::filesystem::path startupScene = {},
        bool hideTools = false,
        bool terrainFrustumCullingEnabled = true
    );
    ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    void run();
    void captureFrame(float progress, float time, int width, int height,
                      const std::filesystem::path& output, bool castQ = false);

private:
    void initWindow(int width, int height, bool hidden);
    void mainLoop();

    GLFWwindow* window_ = nullptr;
    std::unique_ptr<Renderer> renderer_;
    std::filesystem::path startupScene_;
    bool hideTools_ = false;
    bool terrainFrustumCullingEnabled_ = true;
};

} // namespace VulkCore
