#include "vulkcore/Renderer/Renderer.hpp"
#include "RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include "vulkcore/Renderer/Vulkan/VertexLayout.hpp"
#include "SceneLoadTask.hpp"
#include "HdrComposition.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

namespace VulkCore {
using namespace renderer_detail;

SceneLoadTask Renderer::prepareScenePipelines(bool incremental) {
    // Warm visible and off-camera materials while the loading UI can still draw.
    std::unordered_set<std::uint32_t> preparedMaterials;
    for (const MeshPart& part : document_.mesh.parts) {
        if (!incremental && !part.terrainBounds && !grassLodForLayer(part.nodeId - kGrassLodNodeBase)) continue;
        const std::uint32_t index = materialIndexForPart(part);
        if (index >= document_.mesh.materials.size() || !preparedMaterials.insert(index).second) continue;
        const MaterialData& material = document_.mesh.materials[index];
        const bool hdr = gpu_.targets.hdrComposition_ != nullptr;
        if (material.doubleSided && material.drawBackFacesFirst && isTransparentMaterial(material)) {
            gpu_.graphicsPipelineForMaterial(material, hdr, VK_CULL_MODE_FRONT_BIT);
            gpu_.graphicsPipelineForMaterial(material, hdr, VK_CULL_MODE_BACK_BIT);
        } else {
            gpu_.graphicsPipelineForMaterial(material, hdr,
                material.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT);
        }
        if (incremental) co_yield 0;
    }
    co_return true;
}

std::uint32_t Renderer::materialIndexForPart(const MeshPart& part) const {
    const std::int32_t overrideIndex = inheritedMaterialOverrideForSceneNode(part.nodeId);
    if (overrideIndex >= 0 &&
        static_cast<std::size_t>(overrideIndex) < document_.mesh.materials.size()) {
        return static_cast<std::uint32_t>(overrideIndex);
    }
    return part.materialIndex;
}

void Renderer::createMeshData() {
    initializeEmptyScene();
}



} // namespace VulkCore
