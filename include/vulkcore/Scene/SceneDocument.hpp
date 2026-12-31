#pragma once

#include "vulkcore/Renderer/Mesh.hpp"
#include "vulkcore/Scene/SceneTypes.hpp"

#include <unordered_map>
#include <unordered_set>

namespace VulkCore {

inline constexpr std::uint32_t kSceneModelNodeStride = 1'000'000u;

struct SceneModelResource {
    std::uint32_t rootNodeId = 0;
    std::filesystem::path path;
    std::uint32_t materialStart = 0;
    std::uint32_t materialCount = 0;
    bool playerModel = false;
};

// One rigid model per candidate. A slot is identified by (owner, bone).
struct BoneAttachment {
    std::uint32_t owner = 0;
    std::uint32_t model = 0;
    std::string bone;
    bool equipped = false;
    glm::vec3 translation{0};
    glm::vec3 rotationDegrees{0};
    float scale = 1;
};

struct NodeRef {
    std::uint64_t sceneEpoch;
    std::uint32_t nodeId;
    std::uint64_t generation;

    bool operator==(const NodeRef&) const = default;
};

// Own the active CPU tree. MeshData remains the import boundary during P2.
class SceneDocument {
public:
    MeshData mesh;
    std::filesystem::path path;
    std::vector<SceneModelResource> models;
    std::vector<BoneAttachment> attachments;
    std::unordered_map<std::uint32_t, EnemyPatrol> patrols;
    std::unordered_map<std::uint32_t, CharacterCapsule> characterCapsules;
    std::unordered_map<std::uint32_t, ColliderType> staticColliders;
    std::unordered_set<std::uint32_t> removed;
    std::vector<std::string> extraRecords;

    void replaceMesh(MeshData replacement = {});
    NodeRef reference(std::uint32_t id) const;
    void invalidate(std::uint32_t id);
    ModelNode* resolve(NodeRef ref);
    const ModelNode* resolve(NodeRef ref) const;

private:
    std::uint64_t epoch_ = 1;
    std::unordered_map<std::uint32_t, std::uint64_t> generations_;
};

ModelNode* findModelNodeById(ModelNode& node, std::uint32_t nodeId);
ModelNode* findSceneNodeById(MeshData& meshData, std::uint32_t nodeId);
bool hasNodeTransformSettings(const ModelNode& node);

} // namespace VulkCore
