#pragma once

#include "vulkcore/Session/SceneSession.hpp"
#include <algorithm>

namespace VulkCore {

enum class EditorSelection { None, Node, Skybox, Environment, GrassGround, PlayerSettings };

struct EditorSession {
    EditorSelection editorSelection_ = EditorSelection::None;
    std::optional<std::uint32_t> editorPart_;
    std::optional<NodeRef> selectedNode_;
    std::optional<NodeRef> pendingSceneNodeRemoval_;
    bool sceneEditMode_ = false;

    void clearSelection(EditorSelection kind = EditorSelection::None) {
        editorSelection_ = kind;
        selectedNode_.reset();
        editorPart_.reset();
    }

    bool select(const SceneSession& session, NodeRef ref, std::optional<std::uint32_t> part = {}) {
        const auto* node = session.node(ref);
        if (!node || (part && std::find(node->meshPartIndices.begin(), node->meshPartIndices.end(),
            *part) == node->meshPartIndices.end())) return false;
        selectedNode_ = ref;
        editorSelection_ = EditorSelection::Node;
        editorPart_ = part;
        return true;
    }

    void queueRemoval() { pendingSceneNodeRemoval_ = selectedNode_; }
    bool flushRemoval(SceneSession& session, const std::function<bool(NodeRef)>& remove) {
        const auto ref = pendingSceneNodeRemoval_;
        pendingSceneNodeRemoval_.reset();
        if (!ref || !session.node(*ref) || !remove(*ref)) return false;
        clearSelection();
        return true;
    }
};

} // namespace VulkCore
