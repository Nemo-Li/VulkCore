#include "vulkcore/Platform/Window.hpp"
#include <backends/imgui_impl_glfw.h>

namespace VulkCore {
bool initializeWindowImGui(Window* window) { return ImGui_ImplGlfw_InitForVulkan(window, true); }
void shutdownWindowImGui() { ImGui_ImplGlfw_Shutdown(); }
void newWindowImGuiFrame(Window*, VkExtent2D) { ImGui_ImplGlfw_NewFrame(); }

} // namespace VulkCore
