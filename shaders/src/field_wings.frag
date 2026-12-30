#version 450
#extension GL_GOOGLE_include_directive : require
#include "field_space.glsl"
#include "scene_fog.glsl"
#include "sun_shadow.glsl"

layout(set = 0, binding = 1) uniform sampler2D uLife;
layout(location = 0) in vec2 vUv;
layout(location = 1) in vec3 vWorld;
layout(location = 2) in float vLit;
layout(location = 3) in float vPalette;
layout(location = 4) in float vWing;
layout(location = 5) in float vThrough;
layout(location = 6) in float vPulse;
layout(location = 12) in vec3 shadowPosition;
layout(location = 13) in vec3 shadowNormal;
layout(location = 0) out vec4 outColor;

vec3 bodyColor(float palette) {
    if (palette < 0.5) return vec3(0.030, 0.045, 0.12);
    if (palette < 1.5) return vec3(0.10, 0.045, 0.02);
    if (abs(palette - 3.0) < 0.5) return vec3(0.05, 0.26, 0.34);
    return vec3(0.22, 0.20, 0.19);
}

void main() {
    vec3 paint = bodyColor(vPalette);
    float glow = 0.0;
    if (vWing > 0.5) {
        vec4 pattern = texture(uLife, vUv);
        paint = pattern.rgb * 1.18;
        glow = pattern.a;
        if (vPalette > 3.5) paint *= vec3(1.06, 0.80, 0.10);
    }
    float visibility = sunVisibility(shadowPosition, normalize(shadowNormal));
    float light = mix(0.25, 1.0, visibility) * clamp(vLit, 0.0, 1.0);
    vec3 color = sunlit(paint, light) + paint * vThrough * 0.28;
    if (abs(vPalette - 3.0) < 0.5) {
        color = color * 0.72 + vec3(0.10, 0.66, 0.68) * glow * glow * vPulse * 0.85;
    }
    vec3 scene = (ubo.model * vec4(vWorld, 1.0)).xyz;
    outColor = vec4(paintedTerrain() ? applySceneFog(color, sceneFogAt(scene, true)) : fieldHaze(color, vWorld), 1.0);
}
