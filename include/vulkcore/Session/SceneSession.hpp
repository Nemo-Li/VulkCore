#pragma once

#include "vulkcore/Simulation/SimulationWorld.hpp"
#include "vulkcore/Terrain/RoadPaint.hpp"
#include "vulkcore/Terrain/ScenePlacement.hpp"

namespace VulkCore {

inline constexpr std::uint32_t kTerrainSceneNodeId = 0xE0000000u;
inline constexpr std::uint32_t kTerrainRoadSceneNodeId = 0xE2000000u;

enum class SceneChange { None, Open, Create, Close };

struct SceneRequest {
    SceneChange action = SceneChange::None;
    std::filesystem::path path;
};

struct PlacedBatch {
    PlacementBatch layout;
    std::optional<std::size_t> modelIndex;
};

struct ImportDefaults {
    ColliderConfig collider{ColliderType::GravityBox};
    std::string modelGroup;
    std::string idleClip;
};

ImportDefaults readImportDefaults(const std::filesystem::path& file, const std::filesystem::path& model);

struct DropContext {
    ImportDefaults defaults;
    glm::vec3 target{};
    glm::vec2 viewDirection{};
    glm::vec3 modelCenter{};
    float modelScale = 1;
    std::optional<glm::vec3> player;
    glm::vec3 terrainCenter{};
    std::function<std::optional<float>(glm::vec2)> height;
};

// Only the runtime host assembles imported assets and binds mutable simulation state.
class SceneSession {
    friend class Renderer;
public:
    const SceneDocument& document() const { return document_; }
    const ModelNode* node(NodeRef ref) const { return document_.resolve(ref); }
    const ModelNode* node(std::uint32_t id) const { return node(document_.reference(id)); }
    void replaceMesh(MeshData mesh);
    const SkeletalAnimationInstance* animation(std::uint32_t id, bool viewer) const;
    bool editAnimation(std::uint32_t id, bool viewer, const std::function<bool(SkeletalAnimationInstance&)>& edit);
    bool showViewerModel(std::size_t index, std::optional<std::size_t> shape);

    std::uint64_t revision() const { return revision_; }
    bool dirty() const { return revision_ != savedRevision_; }
    void changed(bool modified = true) { if (modified) ++revision_; }
    void markSaved() { savedRevision_ = revision_; }
    void request(SceneChange action, std::filesystem::path path = {});
    void confirmDiscard() { confirmed_ = true; }
    SceneChange pending() const { return pending_.action; }
    bool needsConfirmation() const { return pending() != SceneChange::None && dirty() && !confirmed_; }
    std::optional<SceneRequest> takeRequest();

    // Callbacks run synchronously. They must not keep references or replace the tree.
    bool editNode(NodeRef ref, const std::function<bool(ModelNode&)>& edit);
    bool editMaterial(std::size_t index, const std::function<bool(MaterialData&)>& edit);
    // Pass zero to clear a slot.
    bool equip(NodeRef owner, std::string_view bone, std::uint32_t model);
    bool setPatrol(NodeRef ref, EnemyPatrol patrol);
    bool usesGravity(std::uint32_t id) const { return simulation_.gravity.contains(id); }
    ColliderConfig collider(std::uint32_t id) const;
    bool setCollider(NodeRef ref, ColliderConfig config);
    bool placeImportedNode(NodeRef ref, const std::filesystem::path& path, const DropContext& input);
    std::vector<std::uint32_t> removeSubtree(NodeRef ref, bool authored = true);

    const RoadPaint& roads() const { return roadPaint_; }
    bool paintRoad(RoadSurface surface, float radius, glm::vec2 point, bool continuing);
    const auto& placements() const { return placementBatches_; }
    bool addPlacement(PlacementBatch layout, std::size_t model);
    bool replacePlacement(std::size_t index, PlacementBatch layout);
    bool moveInstance(std::size_t batch, std::size_t instance, glm::vec3 position);
    bool removePlacement(std::size_t index);

private:

    SceneDocument document_;
    SimulationWorld simulation_;
    RoadPaint roadPaint_;
    std::vector<PlacedBatch> placementBatches_;
    SceneRequest pending_;
    bool confirmed_ = false;
    std::uint64_t revision_ = 0;
    std::uint64_t savedRevision_ = 0;
};

} // namespace VulkCore
