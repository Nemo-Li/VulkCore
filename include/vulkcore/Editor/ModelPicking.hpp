#pragma once

#include "vulkcore/Scene/SceneDocument.hpp"
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtx/intersect.hpp>

namespace VulkCore {

struct ModelHit {
    std::uint32_t root;
    glm::vec3 point;
};

inline std::optional<ModelHit> pickModel(const SceneDocument& scene, glm::vec3 origin,
    glm::vec3 direction, float limit, const auto& visible, const auto& transform) {
    std::optional<ModelHit> hit;
    const auto& mesh = scene.mesh;
    const auto visit = [&](const auto& self, const ModelNode& node, std::uint32_t root) -> void {
        if (!visible(node.nodeId)) return;
        if (!node.meshPartIndices.empty()) {
            const auto local = glm::inverse(transform(node.nodeId));
            const glm::vec3 start(local * glm::vec4(origin, 1));
            // Keep the ray parameter in scene units even for scaled children.
            const glm::vec3 ray(local * glm::vec4(direction, 0));
            const auto vertex = [&](std::size_t i) { return mesh.vertices[mesh.indices[i]].position; };
            for (const auto index : node.meshPartIndices) {
                const auto& part = mesh.parts[index];
                for (std::size_t i = part.firstIndex, end = i + part.indexCount; i + 2 < end; i += 3) {
                    glm::vec2 bary;
                    float distance;
                    if (glm::intersectRayTriangle(start, ray, vertex(i), vertex(i + 1), vertex(i + 2),
                            bary, distance) && distance > 0 && distance < limit) {
                        limit = distance;
                        hit = ModelHit{root, origin + direction * distance};
                    }
                }
            }
        }
        for (const auto& child : node.children) self(self, child, root);
    };
    for (const auto& model : scene.models) {
        if (const auto* root = scene.resolve(scene.reference(model.rootNodeId)))
            visit(visit, *root, root->nodeId);
    }
    return hit;
}

inline std::optional<glm::vec3> dragPoint(glm::vec3 origin, glm::vec3 direction,
    glm::vec3 point, glm::vec3 normal) {
    const float angle = glm::dot(direction, normal);
    if (std::abs(angle) < 0.001f) return {};
    const float distance = glm::dot(point - origin, normal) / angle;
    if (!(distance > 0) || !std::isfinite(distance)) return {};
    return origin + distance * direction;
}

} // namespace VulkCore
