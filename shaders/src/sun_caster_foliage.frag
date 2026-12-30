#version 450
#extension GL_GOOGLE_include_directive : require
#include "meadow_air.glsl"

layout(location = 0) in vec2 leafUv;
layout(location = 1) in vec3 world;
layout(set = 0, binding = 1) uniform sampler2D leaves;

void main() {
    // Align small openings along the sun ray across every layer of the crown.
    vec2 q = world.xz - uSun.xz / max(uSun.y, 0.001) * (world.y - fieldOrigin.y);
    vec2 uv = ubo.terrainStyle.x > 0.5 ? clamp(q * 0.31, 0.0, 1.0) : fract(q * 0.31);
    float holes = texture(leaves, vec2(uv.x, 1.0 - uv.y)).r;
    if (texture(leaves, leafUv).a < 0.45 ||
        noise2(q * 2.1 + 3.0) * 0.60 + noise2(q * 5.1) * 0.40 + (holes - 0.5) * 1.1 > 0.655) discard;
}
