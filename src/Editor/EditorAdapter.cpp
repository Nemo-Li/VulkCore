#include "vulkcore/Renderer/Renderer.hpp"
#include "../Renderer/RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <utility>
#include "vulkcore/Terrain/Terrain.hpp"
#include "vulkcore/Physics/PhysicsWorld.hpp"

namespace VulkCore {
using namespace renderer_detail;

void Renderer::initializeResourceBrowser(const std::filesystem::path& root) { editor_.initializeResourceBrowser(root); }
void Renderer::queueEditorDrop(std::vector<std::filesystem::path> paths, double x, double y) {
    editor_.queueEditorDrop(std::move(paths), x, y);
}
void Renderer::queueSceneOpen(const std::filesystem::path& path) { editor_.queueSceneOpen(path); }
void Renderer::queueModelViewerDrop(std::vector<std::filesystem::path> paths) {
    editor_.queueModelViewerDrop(std::move(paths));
}

} // namespace VulkCore
