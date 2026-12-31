#include "vulkcore/Scene/SceneDocument.hpp"

#include <utility>

namespace VulkCore {

namespace {
template<class Node>
Node* findInTree(Node& node, std::uint32_t id) {
    if (node.nodeId == id) return &node;
    for (auto& child : node.children) {
        if (auto* found = findInTree(child, id)) return found;
    }
    return nullptr;
}

template<class Mesh>
auto findInScene(Mesh& mesh, std::uint32_t id) -> decltype(&mesh.hierarchy) {
    if (auto* found = findInTree(mesh.hierarchy, id)) return found;
    for (auto& node : mesh.additionalNodes) {
        if (auto* found = findInTree(node, id)) return found;
    }
    return nullptr;
}
} // namespace

ModelNode* findModelNodeById(ModelNode& node, std::uint32_t nodeId) {
    return findInTree(node, nodeId);
}

ModelNode* findSceneNodeById(MeshData& meshData, std::uint32_t nodeId) {
    return findInScene(meshData, nodeId);
}

bool hasNodeTransformSettings(const ModelNode& node) {
    return node.transformTranslation != glm::vec3(0.0f) ||
        node.transformRotationDegrees != glm::vec3(0.0f) ||
        node.transformScaleFactor != 1.0f;
}

void SceneDocument::replaceMesh(MeshData replacement) {
    ++epoch_;
    generations_.clear();
    models.clear();
    attachments.clear();
    patrols.clear();
    characterCapsules.clear();
    staticColliders.clear();
    removed.clear();
    path.clear();
    extraRecords.clear();
    mesh = std::move(replacement);
}

NodeRef SceneDocument::reference(std::uint32_t id) const {
    const auto it = generations_.find(id);
    return {epoch_, id, it == generations_.end() ? 0 : it->second};
}

void SceneDocument::invalidate(std::uint32_t id) {
    ++generations_[id];
}

ModelNode* SceneDocument::resolve(NodeRef ref) {
    if (ref != reference(ref.nodeId) || removed.contains(ref.nodeId)) return nullptr;
    return findSceneNodeById(mesh, ref.nodeId);
}

const ModelNode* SceneDocument::resolve(NodeRef ref) const {
    if (ref != reference(ref.nodeId) || removed.contains(ref.nodeId)) return nullptr;
    return findInScene(mesh, ref.nodeId);
}

} // namespace VulkCore
