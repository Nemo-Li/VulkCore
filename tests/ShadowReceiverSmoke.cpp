#include "vulkcore/Renderer/ShadowReceiver.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <stdexcept>

namespace {
using namespace VulkCore;

void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

UniformBufferObject camera(float scale, glm::vec3 sun) {
    UniformBufferObject frame;
    frame.model = glm::scale(glm::mat4(1), glm::vec3(scale));
    frame.projection = glm::perspectiveRH_ZO(glm::radians(60.f), 16.f / 9.f, 0.02f * scale, 100.f);
    frame.projection[1][1] *= -1;
    frame.sunLightDirection = glm::vec4(sun, 1);
    frame.cameraPosition.w = scale;
    frame.sunShadowParams = {32 * scale, 256 * scale, 1536, 1};
    const auto light = glm::lookAtRH(glm::vec3(0), -sun, glm::vec3(0, 1, 0));
    for (int i = 0; i < 3; ++i) {
        const float r = (i ? 400.f : 50.f) * scale;
        frame.sunShadowMatrices[i] = glm::orthoRH_ZO(-r, r, -r, r, -r, r) * light;
    }
    return frame;
}

void check(float scale) {
    const glm::mat4 identity(1);
    auto frame = camera(scale, {1, 0, 0});
    const ShadowReceiver close(frame, 0), middle(frame, 1);
    const glm::vec3 farAway(-120, 0, -10), towardSun(120, 0, -10);
    require(!ShadowReceiver{}.outside(identity, farAway, farAway), "Disabled culling rejected a box");
    require(close.outside(identity, farAway, farAway), "Caster behind every receiver");
    require(!close.outside(identity, towardSun, towardSun), "Offscreen caster towards the sun");
    const glm::vec3 overlap(0, 0, -29);
    require(!close.outside(identity, overlap, overlap) && !middle.outside(identity, overlap, overlap),
            "Both maps must cover the overlap");
    require(close.outside(identity, {0, 0, -65}, {2, 1, -55}), "Near cascade beyond split");
    const auto node = glm::scale(glm::translate(identity, {0, 0, -52}), {1, 1, 25});
    require(!close.outside(node, glm::vec3(-1), glm::vec3(1)), "Box crossing a split");
    const ShadowReceiver farSlice(frame, 2, glm::vec3(-195), glm::vec3(195));
    require(farSlice.empty(), "All receivers nearer than final cascade");
    require(!ShadowReceiver(frame, 2).empty(), "Unknown scene bounds must not discard far cascade");

    // An edge spray 41 m away can sample the first cascade when the sun
    // is behind the camera. Its receiver is outside the original 32 m slice.
    frame = camera(scale, {0, 0, 1});
    frame.terrainStyle.x = 1;
    const ShadowReceiver canopy(frame, 0);
    const glm::vec3 anchor(41.f / frame.projection[0][0], 0, -41.f + 9.405f);
    const auto edgeCaster = anchor + glm::vec3(0, 0, 20);
    require(!canopy.outside(identity, edgeCaster, edgeCaster), "Culled a canopy edge caster");
    const auto sample = frame.sunShadowMatrices[0] * frame.model * glm::vec4(anchor, 1);
    const float u = sample.x * 0.5f + 0.5f;
    const float margin = 1.5f / frame.sunShadowParams.z;
    require(canopy.uvBounds().x <= u - margin && canopy.uvBounds().z >= u + margin,
            "Scissor clipped the sunward canopy sample");

    frame.terrainStyle = {-1, 2, 0, 0};
    const ShadowReceiver painted(frame, 0);
    require(!painted.outside(identity, edgeCaster, edgeCaster), "Painted canopy anchor lost");
    require(painted.uvBounds().x <= u - margin && painted.uvBounds().z >= u + margin,
            "Painted canopy PCF clipped");
    require(!painted.outside(identity, {0, 6, -1}, {0, 6, -1}), "Tall grass root lost");

    // Sweep a slanted sun over samples on all frustum edges. The camera
    // moves independently of the terrain's origin and normalization scale.
    const auto sun = glm::normalize(glm::vec3(-0.60f, 0.70f, 0.38f));
    frame = camera(scale, sun);
    frame.model = glm::translate(frame.model, glm::vec3(-4, 2, -7));
    frame.view = glm::lookAtRH(scale * glm::vec3(0, 2, 5), scale * glm::vec3(1, 3, 1), {0, 1, 0});
    const auto world = glm::inverse(frame.view * frame.model);
    const ShadowReceiver hull(frame, 0);
    const auto scissor = hull.uvBounds();
    require(scissor.z - scissor.x < 1 || scissor.w - scissor.y < 1, "Near scissor failed to shrink");
    for (float x : {-1.f, 0.f, 1.f}) for (float y : {-1.f, 0.f, 1.f}) {
        for (float depth : {0.2f, 10.f, 31.99f}) {
            const auto p = world * glm::vec4(x * depth * scale / frame.projection[0][0],
                y * depth * scale / frame.projection[1][1], -depth * scale, 1);
            const auto q = glm::vec3(p) + glm::vec3(0.2f, -0.4f, 0.1f) + sun * 0.55f;
            const auto caster = q + sun * 20.f;
            require(!hull.outside(identity, caster, caster), "Lost an edge caster");
            const auto pixel = frame.sunShadowMatrices[0] * frame.model * glm::vec4(q, 1);
            const glm::vec2 uv = glm::vec2(pixel) * 0.5f + 0.5f;
            for (int i = 0; i < 2; ++i) {
                const float tap = 1.5f / frame.sunShadowParams.z;
                require(scissor[i] <= std::max(0.f, uv[i] - tap) &&
                        scissor[i + 2] >= std::min(1.f, uv[i] + tap), "Scissor dropped a PCF tap");
            }
        }
    }
}
} // namespace

int main() try {
    check(1);
    check(0.003f);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
