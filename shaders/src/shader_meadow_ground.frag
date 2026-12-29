#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_fog.glsl"
#include "sky_clouds.glsl"
#include "sun_shadow.glsl"
#include "meadow_shading.glsl"

layout(location = 0) in vec2 trail; // signed distance to path along X, full width
layout(location = 1) in vec3 normal;
layout(location = 3) in vec3 scenePos;
layout(location = 4) in vec3 world;
layout(location = 0) out vec4 outColor;

void main() {
    vec3 n = normalize(normal);
    vec2 p = world.xz;
    float patchTone = meadowValueNoise(p * 0.24);
    float flecks = meadowValueNoise(p * 3.6);
    float grit = meadowValueNoise(p * 17.0);
    float d = abs(trail.x) + 0.40 * (patchTone - 0.5) + 0.31 * (flecks - 0.5) + 0.08 * (grit - 0.5);
    float edge = d - trail.y * 0.5;
    float road = (1.0 - smoothstep(-0.24, 0.52, edge)) * (1.0 - smoothstep(52.0, 88.0, abs(p.y)));
    vec3 turf = mix(vec3(0.085, 0.30, 0.065), vec3(0.40, 0.62, 0.10), patchTone);
    turf *= meadowMacroTint(p) * (0.86 + 0.22 * flecks);
    vec3 sand = mix(vec3(0.56, 0.29, 0.108), vec3(0.99, 0.75, 0.40), patchTone * 0.6 + flecks * 0.4);
    sand *= 0.93 + 0.14 * grit - 0.15 * smoothstep(0.78, 0.9, grit);
    float slope = 1.0 - smoothstep(0.67, 0.88, n.y + (flecks - 0.5) * 0.1);
    vec3 stone = mix(vec3(0.23, 0.23, 0.29), vec3(0.57, 0.48, 0.45), patchTone);
    float strata = meadowValueNoise(vec2(p.x * 0.33 + p.y * 0.42, world.y * 0.58));
    stone *= 0.80 + 0.28 * strata + 0.14 * smoothstep(0.45, 0.61, patchTone);
    float snow = smoothstep(43.0, 53.0, world.y + patchTone * 5.0 + strata * 3.0) * smoothstep(0.33, 0.72, n.y);
    vec3 pigment = mix(mix(mix(turf, sand, road), stone, slope), vec3(1.2, 1.27, 1.34), snow);
    float vis = sunVisibility(scenePos, sunReceiverNormal(scenePos)) * skyCloudSunTransmission(scenePos);
    float light = smoothstep(-0.15, 0.78, dot(n, normalize(ubo.sunLightDirection.xyz)));
    vec3 lit = pigment * (ubo.ambientLight.rgb * ubo.ambientLight.w * vec3(0.55, 0.62, 0.83)
        + ubo.sunLightColor.rgb * ubo.sunLightDirection.w * (0.48 * light * vis));
    outColor = vec4(applySceneFog(lit, sceneFogAt(scenePos, true)), 1.0);
}
