#version 450
#extension GL_GOOGLE_include_directive : require
#include "field_distance.glsl"

layout(location = 0) in vec3 world;
layout(location = 1) in vec2 bank;
layout(location = 0) out vec4 outColor;

void main() {
    float radius = length(world.xz);
    float azimuth = atan(world.x, -world.z);
    // Layers travelling in opposite directions break up the top edge of the mist.
    float broad = horizonNoise(azimuth, radius * 0.018, ubo.time.w * 0.045, world.y * 0.075 + radius);
    float fine = horizonNoise(azimuth, radius * 0.052, -ubo.time.w * 0.07, world.y * 0.16 - radius);
    float top = bank.y * 0.85;
    float alpha = bank.x * smoothstep(top - 0.15, top + 0.30, broad * 0.6 + fine * 0.4);
    if (alpha < 0.004) discard;
    float glow = horizonGlow(normalize(world - fieldEye()));
    outColor = vec4(uMist * 1.04 + horizonTint * glow, alpha);
}
