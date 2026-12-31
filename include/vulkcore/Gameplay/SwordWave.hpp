#pragma once

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

namespace VulkCore {

// The projectile travels along +Z in its own frame. Sweep the whole interval
// between simulation samples, including the curved tips on either side.
struct SwordSweep {
    static constexpr float halfWidth = 4.6f;
    static constexpr float bow = 2.65f;
    static constexpr float slope = 0.125f;
    glm::vec3 from, to, forward;

    glm::vec3 across() const { return {forward.z, 0, -forward.x}; }
    glm::vec3 normal() const { return glm::normalize(glm::vec3(0, 1, 0) - slope * across()); }

    glm::vec3 offset(float lateral) const {
        const float x = std::clamp(lateral, -halfWidth, halfWidth);
        const float u = x / halfWidth;
        return across() * x + glm::vec3(0, slope * x, 0) - forward * (bow * u * u);
    }

    bool crosses(glm::vec3 center, float radius, float halfHeight, glm::vec3& hit) const {
        const float x = glm::dot(center - from, across());
        if (std::abs(x) > halfWidth + radius) return false;
        const auto start = from + offset(x);
        const float z = glm::dot(center - start, forward);
        const float travel = glm::dot(to - from, forward);
        if (z < -radius || z > travel + radius) return false;
        hit = start + (to - from) * std::clamp(z / std::max(0.0001f, travel), 0.f, 1.f);
        return std::abs(hit.y - center.y) <= halfHeight + 0.15f + slope * radius;
    }
};

} // namespace VulkCore
