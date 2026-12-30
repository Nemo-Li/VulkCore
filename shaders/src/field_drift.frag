#version 450
#extension GL_GOOGLE_include_directive : require
#include "field_space.glsl"
#include "scene_fog.glsl"

layout(set = 0, binding = 1) uniform sampler2D uLife;
layout(location = 0) in vec2 vUv;
layout(location = 1) in vec3 vWorld;
layout(location = 2) in float vKind;
layout(location = 3) in float vLit;
layout(location = 4) in float vShow;
layout(location = 5) in vec3 vTint;
layout(location = 0) out vec4 outColor;

void main() {
    if (vKind > 3.5) {
        vec2 offset = vUv * 2.0 - 1.0;
        vec2 edge = clamp(1.0 - abs(offset), 0.0, 1.0);
        float rays = pow(edge.x, 16.0) * pow(edge.y, 2.0) + pow(edge.y, 16.0) * pow(edge.x, 2.0);
        rays *= clamp(vLit - 0.4, 0.0, 1.0);
        float core = pow(max(0.0, 1.0 - length(offset) * 1.9), 2.0);
        vec3 glow = vec3(1.0, 0.95, 0.70) * (rays * 0.9 + core * 1.1);
        outColor = vec4(glow * vLit * vShow, 0.0);
        return;
    }

    // The third atlas row holds leaves, petals and seeds.
    vec2 cell = vec2(floor(vKind + 0.5), 2.0);
    vec4 paint = texture(uLife, (cell + clamp(vUv, 0.004, 0.996)) * 0.25);
    if (vKind < 1.5 && vTint.g > 0.0) {
        // Keep the painted veins and use the hue of this tree's leaf sprays.
        paint.rgb = vTint * (paint.g / max(vTint.r, vTint.g));
    }
    if (abs(vKind - 2.0) < 0.5) paint.rgb *= vTint;
    float alpha = vKind > 2.5 ? paint.a * 0.9 * smoothstep(0.0, 0.5, vShow)
                              : smoothstep(0.25, 0.75, paint.a);
    if (alpha < 0.02) discard;

    float through = pow(max(0.0, dot(normalize(vWorld - fieldEye()), uSun)), 2.0);
    vec3 color = sunlit(paint.rgb * (vKind > 1.5 ? 1.15 : 1.0), clamp(vLit, 0.0, 1.0));
    color += paint.rgb * through * 0.6;
    vec3 scene = (ubo.model * vec4(vWorld, 1.0)).xyz;
    color = paintedTerrain() ? applySceneFog(color, sceneFogAt(scene, true)) : fieldHaze(color, vWorld);
    outColor = vec4(color * alpha, alpha);
}
