#pragma once

#include <functional>
#include "vulkcore/Render/RenderPacket.hpp"
#include "vulkcore/Terrain/MeadowDetails.hpp"

namespace VulkCore {

struct ForestModel {
    TerrainChunkBounds bounds;
    std::vector<MeshPart> parts;
    std::optional<glm::vec2> meadowCrown = std::nullopt; // local centre height and radius of one procedural tree
    struct Billboard { unsigned tile; float height; };
    std::optional<Billboard> billboard = std::nullopt;
};
struct ForestInstance {
    std::size_t modelIndex;
    glm::mat4 transform;
    std::optional<std::size_t> fixedLod = std::nullopt;
};
inline constexpr float kForestLod1Distance = 42.0f;
inline constexpr float kForestLod2Distance = 115.0f;
inline constexpr float kTreeBillboardDistance = 145.0f;

struct PreviewView {
    const MeshData& mesh;
    std::size_t modelIndex;
    glm::vec3 camera;
    float fov, aspect;
};

struct RenderWorldView {
    // Resolve inherited assignments once for this frame's mesh.
    void bindSceneMesh(const MeshData& mesh);
    std::span<const MeshPart> parts;
    std::span<const MaterialData> materials;
    std::size_t materialSlots = SIZE_MAX;
    std::function<glm::mat4(std::uint32_t)> transform = [](auto) { return glm::mat4(1); };
    std::function<bool(std::uint32_t)> visible = [](auto) { return true; };
    std::function<std::uint32_t(const MeshPart&)> material = [](const auto& p) { return p.materialIndex; };
    std::span<const ForestModel> models;
    std::span<const MeshPart> detailParts;
    std::span<const MeadowDetailRange> detailRanges;
    std::span<const ForestInstance> forest, placements, props;
    std::function<bool(const ForestInstance&)> severed;
    std::span<const DrawItem> fragments;
    std::uint32_t roadNode = UINT32_MAX, sunNode = UINT32_MAX;
    bool separateRoad = false, shadows = false, cullTerrain = true, water = true;
    bool grassReady = false, bladeAlbedo = false, details = false;
    float forwardY = 0;
    std::optional<PreviewView> preview;
};

bool isWaterShaderConfiguration(const ShaderConfiguration& configuration);
bool isTransparentMaterial(const MaterialData& material);

// Coalesce consecutive surviving ranges without changing primitive order.
// Camera and light passes use different rejection tests on the same blocks.
template<class Outside, class Emit>
void visibleTerrainRanges(std::span<const MeshPart::Section> sections, Outside outside, Emit emit) {
    MeshIndexRange run{};
    for (const auto& section : sections) {
        if (outside(section.bounds)) continue;
        if (run.indexCount && run.firstIndex + run.indexCount == section.indices.firstIndex) {
            run.indexCount += section.indices.indexCount;
        } else {
            if (run.indexCount) emit(run);
            run = section.indices;
        }
    }
    if (run.indexCount) emit(run);
}

class RenderExtract {
public:
    // Complete the frame inputs with ordered draw lists and visibility statistics.
    static RenderPacket extract(const RenderWorldView& world, FrameStorage& storage, RenderPacket inputs = {});
};

} // namespace VulkCore
