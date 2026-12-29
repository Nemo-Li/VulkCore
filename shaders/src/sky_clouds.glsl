#ifndef VULKCORE_SKY_CLOUDS_GLSL
#define VULKCORE_SKY_CLOUDS_GLSL

#include "scene_frame.glsl"

// Tileable linear cloud field channels:
// R: Perlin-Worley cumulus billow shape
// G: Fine puffy cotton billow edge erosion
// B: Soft brushed high-altitude stratocumulus / cirrus wisps
// A: Low-frequency macro cloud-bank coverage mask
layout(set = 0, binding = 12) uniform sampler2D skyCloudFields;

const float kCumulusBottomHeight = 1220.0;
const float kCumulusTopHeight = 1600.0;
const float kHighCloudHeight = 2950.0;
const float kCloudShellRadius = 46000.0;
const vec2 kCumulusPeriod = vec2(11500.0, 11500.0);
const vec2 kCumulusWind = vec2(14.0, 6.0);
const vec2 kCumulusOffset = vec2(0.24, 0.38);

// Screen-space Interleaved Gradient Noise to dissolve volumetric slice boundaries smoothly.
float cloudDither(vec2 fragCoord) {
    return fract(52.9829189 * fract(dot(fragCoord, vec2(0.06711056, 0.00583715))));
}

// Curved atmospheric shell intersection so clouds recede naturally toward the horizon.
float cloudShellDistance(float cameraHeight, float layerHeight, float rayY) {
    float r0 = kCloudShellRadius + max(cameraHeight, 0.0);
    float r1 = kCloudShellRadius + layerHeight;
    float b = r0 * rayY;
    float c = r0 * r0 - r1 * r1;
    float disc = b * b - c;
    if (disc <= 0.0) return -1.0;
    return -b + sqrt(disc);
}

// Project sunlight through the cumulus layer to cast soft drifting meadow cloud shadows.
float skyCloudSunTransmission(vec3 scenePosition) {
    float sunHeight = ubo.sunLightDirection.y;
    if (ubo.daylight.z < 0.5 || sunHeight <= 0.05) return 1.0;
    vec3 world = daylightWorldPosition(scenePosition);
    if (world.y >= kCumulusBottomHeight) return 1.0;
    vec2 hit = world.xz + ubo.sunLightDirection.xz * ((kCumulusBottomHeight - world.y) / sunHeight);
    if (ubo.terrainStyle.x > 0.5) {
        // Smaller, slower patches of shadow break up the rolling slopes.
        // Keep the same projection on the trees and the ground below.
        vec2 shadeUv = (hit - vec2(0.84, 0.33) * ubo.daylight.y) / 158.0;
        vec4 bank = textureLod(skyCloudFields, shadeUv, 1.0);
        float cover = smoothstep(0.49, 0.63, bank.r * 0.66 + bank.a * 0.34);
        return 1.0 - 0.47 * cover * smoothstep(0.05, 0.24, sunHeight);
    }
    const vec2 shadowPeriod = vec2(440.0, 440.0);
    const vec2 shadowWind = vec2(9.0, 4.0);
    const vec2 shadowOffset = vec2(0.19, 0.34);
    vec2 uv = (hit - shadowWind * ubo.daylight.y) / shadowPeriod + shadowOffset;
    vec4 field = textureLod(skyCloudFields, uv, 2.5);
    float combined = field.r * 0.70 + field.a * 0.30;
    float shadowPatch = smoothstep(0.51, 0.65, combined);
    float shadowStrength = 0.18 * smoothstep(0.05, 0.24, sunHeight);
    return 1.0 - shadowPatch * shadowStrength;
}

float evalCumulusDensity(vec2 uv, float heightFrac, float mipLod) {
    vec4 base = textureLod(skyCloudFields, uv, mipLod);
    vec2 detailUv = uv * 2.40 + vec2(0.17, -0.23) + ubo.daylight.y * vec2(0.00018, -0.00011);
    float detail = textureLod(skyCloudFields, detailUv, mipLod + 0.2).g;

    // Cumulus vertical envelope: softly flattened fluffy base, smoothly domed billowy top.
    float bottomRound = smoothstep(0.0, 0.22, heightFrac);
    float topDome = 1.0 - smoothstep(0.30, 1.0, heightFrac);
    float verticalProfile = bottomRound * (0.30 + 0.70 * topDome);

    // Combine rounded Perlin-Worley cumulus lobes with macro cloud-bank coverage (~38% sky cover).
    float macroShape = base.r * 0.66 + base.a * 0.34;
    float heightThreshold = mix(0.448, 0.516, pow(heightFrac, 0.85));
    float eroded = macroShape - (1.0 - detail) * mix(0.11, 0.16, heightFrac);
    float d = smoothstep(heightThreshold, heightThreshold + 0.082, eroded);
    return d * verticalProfile;
}

// Painterly multi-slice volumetric BOTW cumulus cloud bank with smooth IGN raymarch jitter.
vec4 sampleCumulusClouds(vec3 camera, vec3 ray, vec3 sun, vec3 sunlight) {
    if (ray.y <= 0.002) return vec4(0.0);
    float horizonMask = smoothstep(0.005, 0.050, ray.y);
    if (horizonMask <= 0.0) return vec4(0.0);

    float daylight = smoothstep(-0.12, 0.20, sun.y) *
        clamp(max(max(sunlight.r, sunlight.g), sunlight.b) * 0.55, 0.0, 1.0);
    float goldenHour = 1.0 - smoothstep(0.06, 0.45, sun.y);

    // Gently compress cloud thickness at grazing horizon angles so steps never separate into bands.
    float thicknessScale = mix(0.32, 1.0, smoothstep(0.03, 0.28, ray.y));
    float topHeight = mix(kCumulusBottomHeight, kCumulusTopHeight, thicknessScale);
    float midHeight = 0.5 * (kCumulusBottomHeight + topHeight);
    float midDist = cloudShellDistance(camera.y, midHeight, ray.y);
    if (midDist <= 0.0) return vec4(0.0);
    float distFade = 1.0 - smoothstep(14500.0, 30000.0, midDist);
    if (distFade <= 0.0) return vec4(0.0);

    float mipLod = clamp(log2(max(midDist / 5500.0, 1.0)) * 0.65, 0.0, 2.2);
    vec2 windDrift = kCumulusWind * ubo.daylight.y;
    vec2 sunStepUv = sun.xz * (300.0 / kCumulusPeriod);

    // BOTW midday cloud colors (linear space, tuned for PBR Neutral tone mapping):
    // Luminous creamy-white sunlit tops + bright pastel sky-blue shaded undersides (never dark grey).
    vec3 dayTopColor = vec3(1.06, 1.11, 1.14);
    vec3 dayBaseColor = vec3(0.48, 0.72, 0.87);
    vec3 goldenTopColor = vec3(1.10, 0.74, 0.46);
    vec3 goldenBaseColor = vec3(0.48, 0.42, 0.56);
    vec3 litColor = mix(dayTopColor, goldenTopColor, goldenHour * 0.65);
    vec3 shadowColor = mix(dayBaseColor, goldenBaseColor, goldenHour * 0.55);
    vec3 nightColor = vec3(0.08, 0.12, 0.20);

    float sunCos = clamp(dot(ray, sun), -1.0, 1.0);
    float silverLining = pow(max(sunCos, 0.0), 6.0) * 0.16 + pow(max(sunCos, 0.0), 20.0) * 0.20;

    float d0 = cloudShellDistance(camera.y, kCumulusBottomHeight, ray.y);
    float d1 = cloudShellDistance(camera.y, topHeight, ray.y);
    if (d0 <= 0.0 || d1 <= d0) return vec4(0.0);

    const int kSteps = 16;
    float jitter = cloudDither(gl_FragCoord.xy);
    vec3 accumColor = vec3(0.0);
    float transmittance = 1.0;

    for (int i = 0; i < kSteps; ++i) {
        float h = (float(i) + jitter) / float(kSteps);
        float dist = mix(d0, d1, h);

        vec2 worldXZ = camera.xz + ray.xz * dist;
        vec2 uv = (worldXZ - windDrift) / kCumulusPeriod + kCumulusOffset;
        float density = evalCumulusDensity(uv, h, mipLod);
        if (density <= 0.002) continue;

        // Directional sun occlusion sample shifted toward the sun and slightly higher in the cloud.
        float sunHeight = min(h + 0.22, 0.98);
        float sunDensity = evalCumulusDensity(uv + sunStepUv, sunHeight, mipLod + 0.5);
        float directLit = exp(-sunDensity * 1.45);
        float verticalLit = smoothstep(0.06, 0.80, h);
        float illumination = clamp(0.22 + 0.46 * verticalLit + 0.44 * directLit, 0.0, 1.0);

        vec3 sliceColor = mix(shadowColor, litColor, illumination);
        sliceColor += litColor * silverLining * (0.45 + 0.55 * directLit) * (1.0 - density * 0.45);
        sliceColor = mix(nightColor, sliceColor, daylight);

        // Smooth per-step extinction for soft feathered edges and bright fluffy cores.
        float sliceAlpha = 1.0 - exp(-density * (3.6 / float(kSteps)));
        accumColor += transmittance * sliceColor * sliceAlpha;
        transmittance *= (1.0 - sliceAlpha);
        if (transmittance < 0.03) break;
    }

    float coverage = clamp(1.0 - transmittance, 0.0, 1.0);
    if (coverage <= 0.001) return vec4(0.0);

    vec3 finalColor = accumColor / coverage;
    // Soft aerial perspective blends distant low-angle clouds smoothly into the pale cyan horizon.
    float aerialMix = smoothstep(7500.0, 22000.0, midDist) * 0.52;
    vec3 horizonHaze = mix(nightColor, vec3(0.56, 0.85, 0.92), daylight);
    finalColor = mix(finalColor, horizonHaze, aerialMix);

    return vec4(finalColor, coverage * horizonMask * distFade * 0.86);
}

// Delicate high-altitude brushed painterly cloud veil behind the cumulus layer.
vec4 sampleHighWisps(vec3 camera, vec3 ray, vec3 sun, vec3 sunlight) {
    if (ray.y <= 0.004) return vec4(0.0);
    float dist = cloudShellDistance(camera.y, kHighCloudHeight, ray.y);
    if (dist <= 0.0) return vec4(0.0);
    float fade = (1.0 - smoothstep(18000.0, 36000.0, dist)) * smoothstep(0.008, 0.065, ray.y);
    if (fade <= 0.0) return vec4(0.0);

    vec2 worldXZ = camera.xz + ray.xz * dist;
    vec2 uv = (worldXZ - vec2(22.0, 9.0) * ubo.daylight.y) / vec2(20000.0, 16000.0) + vec2(0.47, 0.63);
    float mipLod = clamp(log2(max(dist / 6500.0, 1.0)) * 0.6, 0.0, 2.2);
    vec4 s = textureLod(skyCloudFields, uv, mipLod);
    float detail = textureLod(skyCloudFields, uv * 2.1 + vec2(0.31, 0.14), mipLod + 0.3).g;
    float wisp = smoothstep(0.57, 0.74, s.b * 0.72 + s.a * 0.16 + detail * 0.12);

    float daylight = smoothstep(-0.12, 0.20, sun.y) *
        clamp(max(max(sunlight.r, sunlight.g), sunlight.b) * 0.55, 0.0, 1.0);
    float goldenHour = 1.0 - smoothstep(0.06, 0.45, sun.y);
    vec3 dayWisp = mix(vec3(0.92, 0.97, 1.00), vec3(1.02, 0.78, 0.58), goldenHour * 0.55);
    vec3 color = mix(vec3(0.10, 0.15, 0.24), dayWisp, daylight);
    return vec4(color, wisp * fade * 0.36);
}

vec3 compositeSkyClouds(vec3 background, vec3 ray, vec3 sun, vec3 sunlight) {
    if (ubo.daylight.z < 0.5 || ray.y <= 0.0) return background;
    vec3 camera = daylightWorldPosition(ubo.cameraPosition.xyz);
    vec4 high = sampleHighWisps(camera, ray, sun, sunlight);
    vec4 cumulus = sampleCumulusClouds(camera, ray, sun, sunlight);
    background = mix(background, high.rgb, high.a);
    return mix(background, cumulus.rgb, cumulus.a);
}

#endif
