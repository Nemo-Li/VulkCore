#pragma once

#include "vulkcore/Physics/PhysicsWorld.hpp"
#include <imgui.h>

namespace VulkCore::renderer_detail {
inline std::optional<PhysicsWorld::AimRay> screenAimRay(const glm::mat4& clipFromScene, glm::vec2 mouse) {
    const auto* viewport = ImGui::GetMainViewport();
    const glm::dvec2 size(viewport->Size.x, viewport->Size.y);
    if (size.x <= 0.0 || size.y <= 0.0) return std::nullopt;
    const glm::dvec2 uv = glm::dvec2(mouse.x - viewport->Pos.x, mouse.y - viewport->Pos.y) / size;
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x >= 1.0 || uv.y >= 1.0) return std::nullopt;
    const glm::dvec2 ndc = uv * 2.0 - 1.0;
    const glm::dmat4 sceneFromClip = glm::inverse(glm::dmat4(clipFromScene));
    const glm::dvec4 near = sceneFromClip * glm::dvec4(ndc, 0.0, 1.0);
    const glm::dvec4 ahead = sceneFromClip * glm::dvec4(ndc, 0.99, 1.0);
    const glm::dvec3 origin = glm::dvec3(near) / near.w;
    const glm::vec3 direction(glm::normalize(glm::dvec3(ahead) / ahead.w - origin));
    return PhysicsWorld::AimRay{glm::vec3(origin), direction};
}
} // namespace VulkCore::renderer_detail
