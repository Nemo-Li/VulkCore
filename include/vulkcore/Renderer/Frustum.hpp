#pragma once

#include <algorithm>
#include <cmath>
#include <initializer_list>

#include <glm/glm.hpp>

namespace VulkCore {

inline bool isOutsideVulkanFrustum(
    const glm::mat4& clipFromLocal,
    const glm::vec3& minimum,
    const glm::vec3& maximum
) {
    // A box that straddles a plane may still generate visible fragments.
    // Reject it only when every corner is outside the same clip plane.
    unsigned outside = 0x3fu;
    for (const float x : {minimum.x, maximum.x}) {
        for (const float y : {minimum.y, maximum.y}) {
            for (const float z : {minimum.z, maximum.z}) {
                const glm::vec4 clip = clipFromLocal * glm::vec4(x, y, z, 1.0f);
                if (!std::isfinite(clip.x) || !std::isfinite(clip.y) ||
                    !std::isfinite(clip.z) || !std::isfinite(clip.w)) {
                    return false;
                }
                const float limit = -1.0e-5f * std::max(1.0f, std::abs(clip.w));
                const unsigned rejected =
                    (clip.w + clip.x < limit ?  1u : 0u) | (clip.w - clip.x < limit ?  2u : 0u) |
                    (clip.w + clip.y < limit ?  4u : 0u) | (clip.w - clip.y < limit ?  8u : 0u) |
                    (         clip.z < limit ? 16u : 0u) | (clip.w - clip.z < limit ? 32u : 0u);
                outside &= rejected;
                // No remaining corner can restore a plane already ruled out.
                if (!outside) return false;
            }
        }
    }

    return outside != 0;
}

} // namespace VulkCore
