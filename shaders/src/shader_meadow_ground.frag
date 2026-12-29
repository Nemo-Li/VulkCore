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
    float vis = sunVisibility(scenePos, sunReceiverNormal(scenePos)) * skyCloudSunTransmission(scenePos);
    float facing = dot(n, normalize(ubo.sunLightDirection.xyz));
    float light = smoothstep(-0.15, 0.78, facing);
    vec3 illumination = ubo.ambientLight.rgb * ubo.ambientLight.w * vec3(0.55, 0.62, 0.83)
        + ubo.sunLightColor.rgb * ubo.sunLightDirection.w * (0.48 * light * vis);
    vec3 lit = mix(turf, sand, road) * illumination;

    // Calmer, larger marks on the hills. Cool down the far wall and tint the
    // foot of each cliff with low mist, keeping its sunlit lip legible.
    float radius = length(p);
    float mountain = smoothstep(68.0, 112.0, radius);
    float washes = meadowValueNoise(p * 0.084);
    vec3 rolling = mix(vec3(0.095,0.245,0.113), vec3(0.36,0.52,0.16), washes) * illumination;
    lit = mix(lit, rolling, smoothstep(27.0, 76.0, radius));
    float flutes = mistNoise(vec2((p.x + p.y * 0.61) * 0.63 + world.y * 0.043, world.y * 0.081));
    float streak = mistNoise(vec2((p.x - p.y * 0.32) * 2.1, world.y * 0.21));
    float plane = smoothstep(-0.11, 0.30, facing + (flutes - 0.5) * 0.38);
    vec3 cliff = mix(vec3(0.024,0.07,0.14), vec3(0.32,0.385,0.465), plane * mix(0.57,1.0,vis));
    cliff *= 0.55 + 0.53 * flutes + 0.29 * streak + 0.17 * smoothstep(0.65,0.79,flutes);
    float top = smoothstep(0.70, 0.95, n.y + 0.16 * (washes - 0.5));
    vec3 distant = mix(cliff, rolling * vec3(0.54,0.68,0.93), top);
    float foot = 1.0 - smoothstep(13.0, 33.0, world.y + 3.0 * washes);
    float depth = distance(daylightWorldPosition(ubo.cameraPosition.xyz), world);
    distant = mix(distant, vec3(0.68,0.86,0.97), foot * smoothstep(18.0, 115.0, depth) * 0.71);
    // Streaks of valley mist separate the foothills from the cooler back range.
    float veil = smoothstep(78.0, 167.0, radius) * (1.0 - smoothstep(18.0, 34.0, world.y));
    distant = mix(distant, vec3(0.79,0.93,0.98), 0.65 * veil * smoothstep(30.0,100.0,depth));
    lit = mix(lit, distant, mountain);
    outColor = vec4(applySceneFog(lit, sceneFogAt(scenePos, true)), 1.0);
}
