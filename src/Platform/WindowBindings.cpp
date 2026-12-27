#include "vulkcore/Platform/WindowBindings.hpp"
#include "vulkcore/Platform/Window.hpp"
#include "vulkcore/Renderer/Renderer.hpp"
#ifdef VULKCORE_DESKTOP_EDITOR
#include <GLFW/glfw3.h>
#endif

namespace VulkCore {

WindowBindings::WindowBindings(Window* window, Renderer& renderer, Drop drop)
    : window_(window), renderer_(renderer), drop_(drop) {
    setWindowUserPointer(window_, this);
    setResizeCallback(window_, [](Window* w, int, int) {
        if (auto* host = static_cast<WindowBindings*>(windowUserPointer(w))) host->renderer_.notifyResize();
    });
#ifdef VULKCORE_DESKTOP_EDITOR
    if (drop_ == Drop::None) return;
    glfwSetDropCallback(window_, [](GLFWwindow* w, int count, const char** paths) {
        auto* host = static_cast<WindowBindings*>(windowUserPointer(w));
        if (!host || count <= 0) return;
        std::vector<std::filesystem::path> files;
        files.reserve(count);
        for (int i = 0; i < count; ++i) {
            const std::string_view path(paths[i]);
            files.emplace_back(std::u8string(path.begin(), path.end()));
        }
        if (host->drop_ == Drop::Viewer) {
            host->renderer_.desktopEditor().queueModelViewerDrop(std::move(files));
        } else {
            double x = 0.0, y = 0.0;
            glfwGetCursorPos(w, &x, &y);
            host->renderer_.desktopEditor().queueEditorDrop(std::move(files), x, y);
        }
    });
#endif
}

WindowBindings::~WindowBindings() {
#ifdef VULKCORE_DESKTOP_EDITOR
    if (drop_ != Drop::None) glfwSetDropCallback(window_, nullptr);
#endif
    setResizeCallback(window_, nullptr);
    setWindowUserPointer(window_, nullptr);
}

} // namespace VulkCore
