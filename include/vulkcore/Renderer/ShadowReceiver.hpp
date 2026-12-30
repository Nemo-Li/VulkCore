#pragma once

#include "vulkcore/Renderer/UniformBuffer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

namespace VulkCore {

// Visible receivers of one directional-light cascade. A caster can be outside
// the camera frustum and still cast into it, so sweep its box away from the
// sun and intersect the distance intervals allowed by the receiver planes.
class ShadowReceiver {
public:
    ShadowReceiver() = default; // Fail open for scenes with unknown displacements.

    ShadowReceiver(const UniformBufferObject& frame, std::size_t cascade,
                   glm::vec3 sceneMin = glm::vec3(1), glm::vec3 sceneMax = glm::vec3(-1)) {
        const auto splits = frame.sunShadowParams;
        if (cascade >= frame.sunShadowMatrices.size() || !(splits.z > 0 && splits.w > 0)) return;
        const glm::vec3 light(frame.sunLightDirection);
        const float scale = frame.cameraPosition.w;
        const auto& shadow = frame.sunShadowMatrices[cascade];
        const float axis = glm::length(glm::vec3(glm::transpose(shadow)[0]));
        if (!(scale > 0 && axis > 0 && glm::length(light) > 0)) return;
        const glm::vec3 sun = glm::normalize(light);
        const float texel = 2.0f / (axis * scale * splits.z);
        if (!std::isfinite(texel)) return;

        // field_foliage.vert samples at the spray centre + 0.25 m along the
        // normal, then up to 3.3 * 1.5 * 1.9 m toward the sun. The largest
        // thinned card has a half-diagonal of 2 * 1.16 * 1.5 / sqrt(2 * 0.42).
        // Painted tiles also sample at leaf anchors and at the roots of
        // displaced grass blades. Include their full reach at the current scale.
        const bool meadow = std::abs(frame.terrainStyle.x) > 0.5f;
        const float lateralPad = frame.paintedTerrain() ? 4.1f * std::max(1.f, frame.terrainStyle.y)
                                                        : (meadow ? 4.1f : 3.0f);
        const float sunOffset = meadow ? 3.3f * 1.5f * 1.9f : 0.0f;
        // The furthest 3x3 PCF tap is 1.5 texels away on each axis. Its
        // receiver-plane depth adjustment divides by a cosine of at least 0.13.
        constexpr float tapRadius = 2.13f;
        const float pad = lateralPad + tapRadius * texel;
        const auto addPlane = [&](glm::vec4 eq) {
            const float length = glm::length(glm::vec3(eq));
            if (!(length > 0)) return;
            eq /= length;
            const float slope = glm::dot(glm::vec3(eq), sun);
            // A ray parallel to the plane can never cross it.
            if (slope != 0 && std::abs(slope) < 1e-6f) return;
            eq.w += pad + std::abs(slope) * (sunOffset + (tapRadius / 0.13f) * texel);
            if (slope != 0) eq /= std::abs(slope);
            planes_[count_++] = {eq, glm::abs(glm::vec3(eq)), glm::sign(slope)};
        };

        // The model normalization is a translation and a uniform scale. All
        // distances used for box tests, including optional bounds, are metres.
        const glm::mat4 view = frame.view * frame.model;
        const glm::vec4 depth = -glm::transpose(view)[2] / scale;
        const float receiverPad = lateralPad + sunOffset * std::abs(glm::dot(glm::vec3(depth), sun));
        const bool bounded = glm::all(glm::lessThanEqual(sceneMin, sceneMax));
        // sun_shadow.glsl starts blending the next cascade at 88% of a split.
        const float start = cascade ? 0.88f * splits[int(cascade) - 1] / scale : 0.0f;
        float end = cascade < 2 ? splits[int(cascade)] / scale : std::numeric_limits<float>::infinity();
        if (bounded) {
            const float centre = glm::dot(depth, glm::vec4((sceneMin + sceneMax) * 0.5f, 1));
            const float radius = glm::dot(glm::abs(glm::vec3(depth)), (sceneMax - sceneMin) * 0.5f);
            if (centre + radius + receiverPad < start || centre - radius - receiverPad > end) {
                empty_ = true;
                return;
            }
            end = std::min(end, centre + radius + receiverPad);
        }
        addPlane(depth - glm::vec4(0, 0, 0, start));
        if (std::isfinite(end)) addPlane(glm::vec4(0, 0, 0, end) - depth);
        const auto clip = glm::transpose(frame.projection * view);
        for (int i = 0; i < 2; ++i) {
            addPlane(clip[3] + clip[i]);
            addPlane(clip[3] - clip[i]);
        }
        if (bounded) {
            for (int i = 0; i < 3; ++i) {
                const glm::vec4 basis = glm::mat4(1)[i];
                addPlane(basis - glm::vec4(0, 0, 0, sceneMin[i]));
                addPlane(glm::vec4(0, 0, 0, sceneMax[i]) - basis);
            }
        }

        // Project the eight camera-slice corners onto the existing light tile.
        // Keep the original projection and texel grid. Only the scissor changes.
        if (frame.projection[3][3] != 0 || !std::isfinite(end)) return;
        const auto viewFromClip = glm::inverse(frame.projection);
        const auto lightFromView = shadow * glm::inverse(frame.view);
        glm::vec2 lo(1), hi(0);
        for (float x : {-1.f, 1.f}) for (float y : {-1.f, 1.f}) {
            const glm::vec3 ray(viewFromClip * glm::vec4(x, y, 0, 1));
            if (!(ray.z < 0)) return;
            for (float z : {std::max(0.f, start - receiverPad), end + receiverPad}) {
                const glm::vec3 p = ray * (z * scale / -ray.z);
                const glm::vec2 uv = glm::vec2(lightFromView * glm::vec4(p, 1)) * 0.5f + 0.5f;
                if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return;
                lo = glm::min(lo, uv);
                hi = glm::max(hi, uv);
            }
        }
        // Translation along an orthographic sunlight ray does not move its UV.
        const float margin = (lateralPad / texel + tapRadius) / splits.z;
        lo = glm::max(lo - margin, glm::vec2(0));
        hi = glm::min(hi + margin, glm::vec2(1));
        if (glm::all(glm::lessThan(lo, hi))) uv_ = {lo, hi};
    }

    bool empty() const { return empty_; }
    glm::vec4 uvBounds() const { return uv_; }

    bool outside(const glm::mat4& worldFromLocal, glm::vec3 minimum, glm::vec3 maximum) const {
        if (empty_ || !count_) return empty_;
        const glm::vec4 centre = worldFromLocal * glm::vec4((minimum + maximum) * 0.5f, 1);
        const glm::vec3 r = (maximum - minimum) * 0.5f;
        const glm::vec3 radius = glm::abs(glm::vec3(worldFromLocal[0])) * r.x +
                                 glm::abs(glm::vec3(worldFromLocal[1])) * r.y +
                                 glm::abs(glm::vec3(worldFromLocal[2])) * r.z;
        float first = 0, last = std::numeric_limits<float>::infinity();
        for (std::size_t i = 0; i < count_; ++i) {
            const auto& p = planes_[i];
            const float support = glm::dot(p.eq, centre) + glm::dot(p.extent, radius);
            if (p.sign > 0) last = std::min(last, support);
            else if (p.sign < 0) first = std::max(first, -support);
            else if (support < 0) return true;
            if (first > last) return true;
        }
        return false;
    }

private:
    struct Plane {
        glm::vec4 eq;
        glm::vec3 extent;
        float sign;
    };
    std::array<Plane, 12> planes_{};
    std::size_t count_ = 0;
    bool empty_ = false;
    glm::vec4 uv_{0, 0, 1, 1};
};

} // namespace VulkCore
