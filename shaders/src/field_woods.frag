#version 450
#extension GL_GOOGLE_include_directive : require
#include "field_distance.glsl"

layout(location = 0) in vec2 local;
layout(location = 1) in vec3 world;
layout(location = 2) flat in float seed;
layout(location = 0) out vec4 outColor;

// Each tree on the skyline is a card. Shade it by the slope of its crown.
float fir(vec2 p, out float light) {
    float tier = fract(p.y * 4.5 + 0.2);
    float radius = (1.0 - p.y) * (0.30 + 0.20 * (1.0 - tier));
    light = clamp(0.5 - p.x * 1.6 + (tier - 0.5) * 0.5, 0.0, 1.0);
    return max(abs(p.x) - radius, 0.08 - p.y);
}

float broadleaf(vec2 p, float phase, out float light) {
    float nearest = 9.0;
    light = 0.0;
    for (int i = 0; i < 6; ++i) {
        float angle = float(i) * 1.7 + phase;
        float spread = i == 0 ? 0.0 : 0.17 + 0.08 * hash1(vec2(float(i), phase + 3.0));
        vec2 center = vec2(cos(angle) * spread * 1.15, 0.55 + sin(angle) * spread);
        float radius = i == 0 ? 0.27 : 0.15 + 0.07 * hash1(vec2(phase + float(i), 5.0));
        vec2 offset = p - center;
        float edge = length(offset) - radius;
        if (edge < nearest) {
            nearest = edge;
            light = clamp(0.52 + dot(offset / radius, vec2(-0.42, 0.60)), 0.0, 1.0);
        }
    }
    return nearest;
}

void main() {
    float phase = seed * 57.0;
    float light;
    float edge = seed > 0.72 ? fir(local, light) : broadleaf(local, phase, light);
    edge += (fieldNoise(local * 17.0 + phase) - 0.5) * 0.10;
    float trunk = max(abs(local.x) - 0.035, local.y - 0.4);
    edge = min(edge, trunk);
    float alpha = clamp(0.5 - edge / max(fwidth(edge), 0.001), 0.0, 1.0);
    if (alpha < 0.2) discard;
    vec3 tint = mix(vec3(0.100, 0.320, 0.130), vec3(0.260, 0.540, 0.140), light);
    vec3 color = sunlit(tint, smoothstep(0.25, 0.75, light));
    outColor = vec4(distantHaze(color, world), alpha);
}
