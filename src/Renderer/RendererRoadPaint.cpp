#include "vulkcore/Renderer/Renderer.hpp"
#include "RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"

#include "vulkcore/Terrain/Terrain.hpp"

namespace VulkCore {
using namespace renderer_detail;

bool Renderer::terrainEditorActive() const {
#ifdef VULKCORE_DESKTOP_EDITOR
#ifdef VULKCORE_HAS_EFFECT_EDITOR
    if (effectEditorSelected_) return false;
#endif
    return mode_ == Mode::Scene && toolUiVisible() && editor_.sceneEditMode_ && terrainScene_ &&
        editor_.sceneEditTool_ != DesktopEditor::SceneEditTool::SelectTransform && fixedFrameOutput_.empty();
#else
    return false;
#endif
}

void Renderer::updateRoadIndex() {
    const bool useRoadLayout = terrainScene_ && terrainScene_->hasRoadLayout();
    const bool paintedTrails = useRoadLayout && terrainMeadowShading_ && gpu_.usesRoadMesh;
    const auto revision = useRoadLayout
        ? ((paintedTrails ? 0xc000000000000000ull : 0x8000000000000000ull) + terrainScene_->roadRevision())
        : session_.roadPaint_.revision();
    if (roadIndexRevision_ != revision) {
        roadIndex_ = useRoadLayout
            ? terrainScene_->buildRoadGpuIndex(paintedTrails)
            : session_.roadPaint_.buildGpuIndex();
        roadIndexRevision_ = revision;
    }
}

} // namespace VulkCore
