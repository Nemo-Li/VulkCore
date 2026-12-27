#pragma once

#include "vulkcore/Platform/WindowInput.hpp"

namespace VulkCore {

class Renderer;

// Hosts keep this registration alive inside the lifetimes of both objects.
class WindowBindings {
public:
    enum class Drop { None, Editor, Viewer };
    WindowBindings(Window* window, Renderer& renderer, Drop drop = Drop::None);
    ~WindowBindings();
    WindowBindings(const WindowBindings&) = delete;
    WindowBindings& operator=(const WindowBindings&) = delete;

private:
    Window* window_;
    Renderer& renderer_;
    Drop drop_;
};

} // namespace VulkCore
