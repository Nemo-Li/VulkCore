#ifndef VULKCORE_SKY_CLOUDS_GLSL
#define VULKCORE_SKY_CLOUDS_GLSL

#include "scene_frame.glsl"

// Tileable linear density fields in RG. BA bend the filaments as they drift.
layout(set = 0, binding = 12) uniform sampler2D skyCloudFields;

struct SkyCloudLayer {
    float height;
    vec2 period;
    vec2 offset;
    vec2 wind;
    float threshold;
    float opacity;
    float streaks;
};

const SkyCloudLayer lowerCloud = SkyCloudLayer(1090.0, vec2(19000.0, 15400.0),
    vec2(0.17, 0.37), vec2(12.0, 5.0), 0.552, 0.36, 0.0);
const SkyCloudLayer middleCloud = SkyCloudLayer(1740.0, vec2(21600.0, 18600.0),
    vec2(0.63, 0.82), vec2(18.0, 8.0), 0.552, 0.28, 1.0);
const SkyCloudLayer highCloud = SkyCloudLayer(2780.0, vec2(27000.0, 19200.0),
    vec2(0.31, 0.11), vec2(24.0, 10.0), 0.560, 0.19, 0.85);

vec2 cloudCoordinates(SkyCloudLayer layer, vec2 position) {
    vec2 uv = (position - layer.wind * ubo.daylight.y) / layer.period;
    uv.x += uv.y * mix(0.27, -0.18, layer.streaks);
    return uv + layer.offset;
}

vec2 cloudEvolution() {
    return ubo.daylight.y * vec2(0.00028, -0.00017);
}

vec2 cloudFieldUV(SkyCloudLayer layer, vec2 uv, vec2 warp) {
    return uv + (warp - 0.5) * mix(vec2(0.125, 0.090), vec2(0.105, 0.063), layer.streaks);
}

float cloudDensity(SkyCloudLayer layer, vec2 fields) {
    float field = mix(fields.r, fields.g, layer.streaks);
    return smoothstep(layer.threshold - 0.070, layer.threshold + 0.145, field);
}

// Project sunlight through the lowest sheet to place a moving soft shadow in
// world space. Use a coarser mip than the visible silhouettes.
float skyCloudSunTransmission(vec3 scenePosition) {
    float sunHeight = ubo.sunLightDirection.y;
    if (ubo.daylight.z < 0.5 || sunHeight <= 0.05) return 1.0;
    vec3 world = daylightWorldPosition(scenePosition);
    if (world.y >= lowerCloud.height) return 1.0;
    vec2 hit = world.xz + ubo.sunLightDirection.xz * ((lowerCloud.height - world.y) / sunHeight);
    // Project meadow-scale drifting cloud patches (~60-140 m) without altering the
    // kilometer-scale skybox sheet parameters shared by sampleSkyCloud.
    const vec2 shadowPeriod = vec2(380.0, 320.0);
    const vec2 shadowWind = vec2(9.0, 4.0);
    const vec2 shadowOffset = vec2(0.19, 0.34);
    vec2 uv = (hit - shadowWind * ubo.daylight.y) / shadowPeriod;
    uv.x += uv.y * 0.24;
    uv += shadowOffset;
    vec2 warp = textureLod(skyCloudFields, uv * 1.6 + cloudEvolution() * 4.0, 2.2).ba;
    float field = textureLod(skyCloudFields, uv + (warp - 0.5) * vec2(0.11, 0.08), 2.8).r;
    float shadowPatch = smoothstep(0.49, 0.62, field);
    float shadowStrength = 0.44 * smoothstep(0.05, 0.22, sunHeight);
    return 1.0 - shadowPatch * shadowStrength;
}

// Returns RGB and coverage of a single textured sheet. Derivatives come from
// the unrepeated UVs so mip selection stays stable across the tile seam.
vec4 sampleSkyCloud(SkyCloudLayer layer, vec3 camera, vec3 ray, vec3 sun, vec3 sunlight) {
    float heightDelta = layer.height - camera.y;
    float verticalRay = ray.y < 0.0 ? min(ray.y, -0.006) : max(ray.y, 0.006);
    float distance = heightDelta / verticalRay;
    vec2 uv = cloudCoordinates(layer, camera.xz + ray.xz * distance);
    vec2 dx = dFdx(uv);
    vec2 dy = dFdy(uv);
    float distant = smoothstep(6500.0, 42000.0, distance);
    float horizonFade = (1.0 - distant) * smoothstep(0.012, 0.057, abs(ray.y));
    if (distance <= 0.0 || horizonFade <= 0.0) return vec4(0.0);

    vec2 warp = textureGrad(skyCloudFields, uv * 2.0 + cloudEvolution(), dx * 2.0, dy * 2.0).ba;
    vec2 fields = textureGrad(skyCloudFields, cloudFieldUV(layer, uv, warp), dx, dy).rg;
    float density = cloudDensity(layer, fields);

    // Thin cloud scatters diffuse daylight even in its denser filaments.
    float daylight = smoothstep(-0.13, 0.16, sun.y) * clamp(max(max(sunlight.r, sunlight.g), sunlight.b), 0.0, 1.0);
    float goldenHour = 1.0 - smoothstep(0.08, 0.53, sun.y);
    vec3 dayColor = mix(vec3(0.94, 0.94, 0.86), vec3(0.86, 0.885, 0.83), density);
    dayColor = mix(dayColor, vec3(0.91, 0.66, 0.48), goldenHour * 0.57);
    dayColor = mix(dayColor, vec3(0.84, 0.88, 0.85), distant * 0.48);
    vec3 color = mix(vec3(0.16, 0.22, 0.31), dayColor, daylight);
    float backlight = pow(max(dot(ray, sun), 0.0), 8.0) * daylight;
    color += sunlight * (0.075 * backlight);
    return vec4(color, density * horizonFade * layer.opacity);
}

vec3 compositeSkyClouds(vec3 background, vec3 ray, vec3 sun, vec3 sunlight) {
    if (ubo.daylight.z < 0.5) return background;
    vec3 camera = daylightWorldPosition(ubo.cameraPosition.xyz);
    vec4 low = sampleSkyCloud(lowerCloud, camera, ray, sun, sunlight);
    vec4 mid = sampleSkyCloud(middleCloud, camera, ray, sun, sunlight);
    vec4 high = sampleSkyCloud(highCloud, camera, ray, sun, sunlight);
    // Upward rays hit low clouds first. Downward rays from above hit high clouds first.
    if (ray.y < 0.0) {
        background = mix(background, low.rgb, low.a);
        background = mix(background, mid.rgb, mid.a);
        return mix(background, high.rgb, high.a);
    }
    background = mix(background, high.rgb, high.a);
    background = mix(background, mid.rgb, mid.a);
    return mix(background, low.rgb, low.a);
}

#endif
