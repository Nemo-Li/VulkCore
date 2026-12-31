#pragma once

#include <span>
#include "vulkcore/Renderer/Mesh.hpp"
#include "vulkcore/Renderer/ParticleSystem.hpp"
#include "vulkcore/Renderer/UniformBuffer.hpp"
#include "vulkcore/Terrain/Grass.hpp"

namespace VulkCore {

inline constexpr std::size_t kGrassLodSlotCount = static_cast<std::size_t>(GrassLod::DistantWoods) + 1;
inline constexpr std::uint32_t kWaterChunkNodeBase = 0xE4000000u;
inline constexpr std::uint32_t kGrassSceneNodeId = 0xE5000000u;
inline constexpr std::uint32_t kGrassLodNodeBase = 0xE5100000u;
inline constexpr float kDashAfterimageFade = 0.30f;
struct PlayerAfterimage {
    struct Part {
        MeshIndexRange indices;
        glm::mat4 transform;
    };
    float age = kDashAfterimageFade;
    std::uint32_t firstVertex = 0;
    std::vector<Vertex> vertices;
    std::vector<Part> parts;
};

struct ParticleDrawRange {
    std::optional<std::uint32_t> nodeId; // No node for the transient ground marker.
    std::uint32_t firstVertex = 0;
    std::uint32_t vertexCount = 0;
    ParticleSystemSettings::BlendMode blendMode =
        ParticleSystemSettings::BlendMode::Additive;
};

struct DrawItem {
    MeshIndexRange indices;
    std::uint32_t materialIndex;
    std::uint32_t nodeId;
    glm::mat4 transform;
    std::optional<GrassLod> grassLod;
    std::optional<TerrainChunkBounds> bounds;
    bool tree = false;
    MeshInstanceRange instances{};
    bool streamed = false; // Instance lane 1 uses the tiled detail buffer.
    std::span<const MeshPart::Section> terrainSections{};
    float foliageWidth = 1.0f; // Compensate for fewer leaf sprays in a distant crown.
    bool sliced = false; // Non-indexed triangles in the runtime slice buffer.
    float cutHeat = 0.0f;
    bool highlighted = false;
};

enum class VertexTarget { Scene, Preview };
struct VertexPatch {
    VertexTarget target;
    std::size_t firstVertex;
    std::span<const Vertex> vertices;
};

struct SkinningJob {
    std::uint32_t firstVertex;
    std::uint32_t firstMatrix;
};

struct PreviewPacket {
    UniformBufferObject camera;
    std::span<const MaterialData> materials;
    std::span<const MeshPart* const> draws;
};

// Borrowed data is valid through synchronous upload and command recording only.
// Static geometry and textures are resident in the backend, addressed by index.
struct RenderPacket {
    bool loading = false;
    UniformBufferObject camera;
    std::optional<glm::mat4> clipFromScene;
    glm::vec3 worldEye{};
    std::span<const MaterialData> materials;
    std::span<const DrawItem> opaque, transparent, casters;
    std::span<const VertexPatch> patches;
    std::span<const SkinningJob> skinning;
    std::span<const SkinMatrix> skinMatrices;
    std::span<const PlayerAfterimage> afterimages;
    std::span<const Vertex> sliceVertices;
    std::uint64_t sliceRevision = 0;
    std::span<const ParticleVertex> particleVertices;
    std::span<const ParticleDrawRange> particles;
    std::span<const Vertex> boundingBox;
    std::optional<PreviewPacket> preview;
    bool needsOpaqueSnapshot = false;
    bool grassGroundCoverEnabled = false;
    float grassBillboardVisibility = 0.0f;
    std::array<bool, kGrassLodSlotCount> activeGrassLods{};
    std::span<const GrassDrawRange> grassRanges;
    std::span<const GrassInstance> grassInstances;
    std::uint64_t grassRevision = 0;
    std::span<const Vertex> detailInstances;
    std::uint64_t detailRevision = 0;
    GrassGrowthSettings grassGrowth;
    float grassHeightScale = 1.0f;
    float ochreDirtRatio = 0;
    glm::ivec3 terrainLayers{-1}; // Meadow rocks or road materials, selected by terrain style.
    std::span<const std::uint32_t> roadIndex;
    std::uint64_t roadRevision = 0;
    std::size_t terrainCandidates = 0, terrainCulled = 0;
    std::array<unsigned, 3> forestLodCounts{}, placementLodCounts{};
    bool tornadoBackground = false;
    bool transitionEnabled = false;
    float transitionProgress = 0;
};

struct FrameStorage {
    std::vector<DrawItem> opaque, transparent, casters;
    std::vector<VertexPatch> patches;
    std::vector<SkinningJob> skinning;
    std::vector<SkinMatrix> skinMatrices;
    std::vector<const MeshPart*> previewDraws;

    void clear() {
        opaque.clear();
        transparent.clear();
        casters.clear();
        patches.clear();
        skinning.clear();
        skinMatrices.clear();
        previewDraws.clear();
    }
};

} // namespace VulkCore
