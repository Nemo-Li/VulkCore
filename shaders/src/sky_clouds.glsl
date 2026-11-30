#ifndef VULKCORE_SKY_CLOUDS_GLSL
#define VULKCORE_SKY_CLOUDS_GLSL

#include "scene_frame.glsl"

// Linear periodic fields. R is the cumulus field, G is the high cloud field,
// and BA supply independent distortion axes.
layout(set = 0, binding = 12) uniform sampler2D skyCloudFields;

struct SkyCloudLayer {
    float height;
    vec2 period;
    vec2 offset;
    vec2 wind;
    float threshold;
    float opacity;
    float highCloud;
};

const SkyCloudLayer lowerCloud = SkyCloudLayer(1080.0, vec2(14700.0, 12900.0),
    vec2(0.17, 0.37), vec2(12.0, 5.0), 0.545, 0.98, 0.0);
const SkyCloudLayer middleCloud = SkyCloudLayer(1830.0, vec2(17700.0, 15300.0),
    vec2(0.63, 0.82), vec2(18.0, 8.0), 0.590, 0.85, 0.0);
const SkyCloudLayer highCloud = SkyCloudLayer(2840.0, vec2(20400.0, 10700.0),
    vec2(0.31, 0.11), vec2(24.0, 10.0), 0.600, 0.29, 1.0);

vec2 cloudCoordinates(SkyCloudLayer layer, vec2 position) {
    return (position - layer.wind * ubo.daylight.y) / layer.period + layer.offset;
}

vec2 cloudEvolution() {
    return ubo.daylight.y * vec2(0.00028, -0.00017);
}

// Project sunlight through the lowest sheet to place a moving soft shadow in
// world space. Use a coarser mip than the visible silhouettes.
float skyCloudSunTransmission(vec3 scenePosition) {
    float sunHeight = ubo.sunLightDirection.y;
    if (ubo.daylight.z < 0.5 || sunHeight <= 0.05) return 1.0;
    vec3 world = daylightWorldPosition(scenePosition);
    if (world.y >= lowerCloud.height) return 1.0;
    vec2 hit = world.xz + ubo.sunLightDirection.xz * ((lowerCloud.height - world.y) / sunHeight);
    vec2 uv = cloudCoordinates(lowerCloud, hit);
    vec2 warp = textureLod(skyCloudFields, uv * 2.0 + cloudEvolution(), 2.0).ba - 0.5;
    float field = textureLod(skyCloudFields, uv + warp * 0.035, 2.3).r;
    float shadow = smoothstep(lowerCloud.threshold - 0.025, lowerCloud.threshold + 0.088, field);
    return 1.0 - shadow * (0.33 * smoothstep(0.05, 0.22, sunHeight));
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
    float horizonFade = 1.0 - smoothstep(6400.0, 18500.0, distance);
    float directionFade = smoothstep(0.012, 0.085, abs(ray.y));
    if (distance <= 0.0 || horizonFade * directionFade <= 0.0) return vec4(0.0);

    vec2 warp = textureGrad(skyCloudFields, uv * 2.0 + cloudEvolution(), dx * 2.0, dy * 2.0).ba - 0.5;
    vec2 shapeUv = uv + warp * mix(0.035, 0.088, layer.highCloud);
    vec4 sampleCenter = textureGrad(skyCloudFields, shapeUv, dx, dy);
    float field = mix(sampleCenter.r, sampleCenter.g, layer.highCloud) + (sampleCenter.b - 0.5) * 0.042;
    vec2 topUv = shapeUv;
    float topContribution = 0.0;

    // A narrower copy above the base adds parallax to the cumulus lobes.
    if (layer.highCloud < 0.5) {
        const float topHeight = 175.0;
        topUv += ray.xz * (topHeight / verticalRay) / layer.period;
        float topField = textureGrad(skyCloudFields, topUv, dx, dy).r - 0.065;
        float topWeight = smoothstep(0.0, 64.0, distance + topHeight / verticalRay) *
            smoothstep(0.06, 0.18, abs(ray.y));
        topContribution = smoothstep(0.0, 0.065, topField - field) * topWeight;
        field = mix(field, topField, topContribution);
    }
    float edgeWidth = mix(0.037, 0.075, layer.highCloud);
    float alpha = smoothstep(layer.threshold - 0.014, layer.threshold + edgeWidth, field);
    if (alpha <= 0.0) return vec4(0.0);

    // A sample displaced toward the sun estimates how much material blocks
    // its light. The directional difference gives the cloud a shaded relief.
    float depth = smoothstep(layer.threshold, layer.threshold + 0.16, field);
    vec2 sunOffset = sun.xz * mix(118.0, 168.0, layer.highCloud) / layer.period;
    vec4 sampleSun = textureGrad(skyCloudFields, shapeUv + sunOffset, dx, dy);
    float ahead = mix(sampleSun.r, sampleSun.g, layer.highCloud);
    if (topContribution > 0.0) {
        float topAhead = textureGrad(skyCloudFields, topUv + sunOffset, dx, dy).r - 0.065;
        ahead = mix(ahead, topAhead, topContribution);
    }
    float relief = smoothstep(-0.021, 0.051, field - ahead);
    float shaded = smoothstep(layer.threshold - 0.025, layer.threshold + 0.13, ahead);
    float sunUp = smoothstep(-0.13, 0.16, sun.y);
    float goldenHour = 1.0 - smoothstep(0.08, 0.53, sun.y);
    float front = 1.0 - smoothstep(-0.55, 0.55, dot(ray, sun));
    float illumination = clamp(0.22 + 0.55 * relief + 0.28 * (1.0 - shaded) + 0.26 * front, 0.0, 1.0);
    vec3 shadowColor = mix(vec3(0.30, 0.39, 0.54), vec3(0.31, 0.23, 0.34), goldenHour);
    vec3 sunnyColor = mix(vec3(0.99, 0.98, 0.95), vec3(1.0, 0.61, 0.36), goldenHour);
    vec3 lightTint = mix(vec3(0.96, 0.98, 1.0), normalize(max(sunlight, vec3(0.001))) * 1.53, 0.46);
    float lightStrength = clamp(max(max(sunlight.r, sunlight.g), sunlight.b), 0.0, 1.0);
    vec3 color = mix(shadowColor, sunnyColor * lightTint, illumination * sunUp * lightStrength);
    color = mix(color, vec3(0.09, 0.13, 0.22), (1.0 - sunUp) * 0.72);

    // Backlighting concentrates near the sun and leaks through thinner edges.
    float backlight = pow(max(dot(ray, sun), 0.0), 9.0) * (1.0 - depth) * sunUp;
    color += sunlight * mix(vec3(0.30, 0.23, 0.14), vec3(0.58, 0.23, 0.075), goldenHour) * backlight;
    return vec4(color, alpha * horizonFade * directionFade * layer.opacity);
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
