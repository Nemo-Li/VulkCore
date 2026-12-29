#ifndef VULKCORE_MEADOW_AIR
#define VULKCORE_MEADOW_AIR
#include "scene_frame.glsl"

// The same linear palette, hash and haze for every layer of the field.
// Adapted from anime-meadow, air.ts and wave.ts (assets/anime_meadow/LICENSE.txt).
#define uSun (ubo.sunLightDirection.xyz)
const vec3 uSunTint = vec3(1.06, 1.0, 0.90);
const vec3 uShade = vec3(0.15, 0.27, 0.38);
const vec3 uHaze = vec3(0.34, 0.60, 0.72);
const vec3 uMist = vec3(0.62, 0.85, 0.95);
const vec3 fieldOrigin = vec3(0.0, 10.0, 0.0);

float descending(float high, float low, float x) { return 1.0 - smoothstep(low, high, x); }

float hash1(vec2 p) {
    vec3 q = fract(p.xyx * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
vec2 hash2(vec2 p) {
    vec3 q = fract(p.xyx * vec3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yzx + 33.33);
    return fract((q.xx + q.yz) * q.zy);
}
// GLSL reserves noise2 for a two-component noise function.
#define noise2 fieldNoise
float fieldNoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash1(i), hash1(i + vec2(1,0)), f.x),
               mix(hash1(i + vec2(0,1)), hash1(i + vec2(1)), f.x), f.y);
}
float fbm2(vec2 p) {
    return noise2(p) * 0.533 + noise2(p * 2.03 + 17.1) * 0.267
        + noise2(p * 4.1 + 5.3) * 0.133 + noise2(p * 8.3 + 29.7) * 0.067;
}
vec3 sunlit(vec3 paint, float light) {
    return paint * mix(uShade, uSunTint, light);
}
// Local lamps from anime-meadow air.ts. The light positions and radii in
// this UBO are in scene units, but the falloff and minimum distance use metres.
vec3 meadowLamp(vec3 position, vec3 normal) {
    vec3 sum = vec3(0.0);
    float scale = max(ubo.cameraPosition.w, 1e-8);
    for (int i = 0; i < int(ubo.effectLightCount.x); ++i) {
        vec4 light = ubo.effectLightPosition[i];
        vec4 radiance = ubo.effectLightColor[i];
        vec3 delta = (light.xyz - position) / scale;
        float d = max(0.25, length(delta));
        float cutoff = 1.0;
        if (light.w > 0.0) {
            float radius = max(0.01, light.w / scale);
            if (d >= radius) continue;
            cutoff -= pow(d / radius, 4.0);
        }
        float facing = 0.4 + 0.6 * max(0.0, dot(normal, delta / d));
        sum += radiance.rgb * pow(d, -radiance.w) * cutoff * cutoff * facing;
    }
    sum *= 0.13;
    return sum / (1.0 + 0.9 * max(sum.r, max(sum.g, sum.b)));
}
vec3 inHaze(vec3 c, vec3 world) {
    vec3 ray = world - daylightWorldPosition(ubo.cameraPosition.xyz);
    float d = length(ray);
    float low = exp(-max(0.0, world.y - fieldOrigin.y) / 26.0);
    float thick = 1.0 - exp(-pow(d / 150.0, 1.35) * mix(0.55, 1.25, low));
    vec3 glow = vec3(0.30, 0.22, 0.10) * pow(max(0.0, dot(ray / max(d, 0.001), uSun)), 6.0);
    c = mix(c, uHaze + glow, thick);
    return mix(c, uMist + glow, smoothstep(165.0, 228.0, length(world.xz)) * 0.9);
}
#endif
