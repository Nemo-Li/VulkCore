#ifndef VULKCORE_WATER_OPTICS_GLSL
#define VULKCORE_WATER_OPTICS_GLSL

#include "sky_atmosphere.glsl"

layout(set = 0, binding = 2) uniform sampler2D sceneColorTexture;
layout(set = 0, binding = 5) uniform sampler2D sceneDepthTexture;

float waterViewDepth(float depth) {
    // Vulkan RH, zero-to-one perspective projection. Lens shifts do not affect Z.
    return ubo.projection[3][2] / (depth + ubo.projection[2][2]);
}

vec2 waterProject(vec3 viewPosition) {
    vec4 clip = ubo.projection * vec4(viewPosition, 1.0);
    return clip.xy / clip.w * 0.5 + 0.5;
}

bool waterOnScreen(vec2 uv) {
    return all(greaterThan(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)));
}

struct WaterRefraction {
    vec3 color;
    float pathLength;
};

WaterRefraction sampleWaterRefraction(vec2 screenUv, vec3 position, vec3 normal, vec3 viewDirection) {
    float sceneScale = max(ubo.cameraPosition.w, 1e-8);
    vec3 viewPosition = (ubo.view * vec4(position, 1.0)).xyz;
    float depth = textureLod(sceneDepthTexture, screenUv, 0.0).r;
    float viewGap = max(waterViewDepth(depth) + viewPosition.z, 0.0);
    vec3 transmitted = mat3(ubo.view) * refract(-viewDirection, normal, 1.0 / 1.333);
    float pathLength = viewGap / (max(-transmitted.z, 0.1) * sceneScale);
    vec3 samplePosition = viewPosition + transmitted * (pathLength * sceneScale);
    vec2 offset = vec2(0.0);
    if (samplePosition.z < 0.0) {
        offset = clamp(waterProject(samplePosition) - screenUv, vec2(-0.024), vec2(0.024));
    }
    vec2 uv = screenUv + offset * smoothstep(0.04, 0.7, viewGap / sceneScale);
    if (waterOnScreen(uv)) {
        float shifted = textureLod(sceneDepthTexture, uv, 0.0).r;
        float shiftedGap = waterViewDepth(shifted) + viewPosition.z;
        // Reject foreground pixels and silhouettes whose depth is discontinuous.
        if (shiftedGap > 0.02 * sceneScale && abs(shiftedGap - viewGap) < max(viewGap * 0.45, sceneScale)) {
            screenUv = uv;
        }
    }
    return WaterRefraction(textureLod(sceneColorTexture, screenUv, 0.0).rgb, min(pathLength, 70.0));
}

// Trace from the actual water pixel into the opaque depth buffer. Return RGB
// with a confidence weight so the environment takes over at screen edges.
vec4 traceWaterReflection(vec3 position, vec3 ray, float roughness) {
    const int steps = 24;
    const float maxDistance = 210.0;
    float sceneScale = max(ubo.cameraPosition.w, 1e-8);
    vec3 origin = (ubo.view * vec4(position, 1.0)).xyz;
    vec3 direction = mat3(ubo.view) * ray;
    float nearDepth = waterViewDepth(0.0);
    float limit = maxDistance * sceneScale;
    if (direction.z > 0.0) limit = min(limit, (-nearDepth * 1.01 - origin.z) / direction.z);
    // Reflection should leave the mean water surface on its visible side.
    if (ray.y <= 0.0 || limit <= 0.0) return vec4(0.0);
    float previous = 0.0;
    bool previousInFront = true;
    for (int i = 1; i <= steps; ++i) {
        float fraction = float(i) / float(steps);
        float distance = fraction * fraction * limit;
        vec3 probe = origin + direction * distance;
        vec2 uv = waterProject(probe);
        if (!waterOnScreen(uv)) break;
        float depth = textureLod(sceneDepthTexture, uv, 0.0).r;
        float gap = -probe.z - waterViewDepth(depth);
        bool inFront = depth >= 1.0 || gap < 0.0;
        if (!inFront && previousInFront) {
            float low = previous;
            float high = distance;
            for (int j = 0; j < 5; ++j) {
                float middle = (low + high) * 0.5;
                vec3 candidate = origin + direction * middle;
                float sampleDepth = textureLod(sceneDepthTexture, waterProject(candidate), 0.0).r;
                if (sampleDepth < 1.0 && -candidate.z >= waterViewDepth(sampleDepth)) high = middle;
                else low = middle;
            }
            probe = origin + direction * high;
            uv = waterProject(probe);
            float hitDepth = waterViewDepth(textureLod(sceneDepthTexture, uv, 0.0).r);
            float hitGap = -probe.z - hitDepth;
            // Reject a nearer silhouette that only appeared because we crossed a depth edge.
            float tolerance = sceneScale * (0.35 + 0.012 * high / sceneScale);
            if (high > 0.16 * sceneScale && hitGap >= 0.0 && hitGap < tolerance) {
                vec2 edge = min(uv, 1.0 - uv);
                float confidence = smoothstep(0.0, 0.065, min(edge.x, edge.y)) *
                    (1.0 - smoothstep(0.65, 1.0, high / (maxDistance * sceneScale))) *
                    (1.0 - smoothstep(0.55, 1.0, hitGap / tolerance));
                vec2 blur = ubo.viewport.zw * (0.4 + 2.4 * roughness);
                vec3 color = 0.5 * textureLod(sceneColorTexture, uv, 0.0).rgb +
                    0.25 * textureLod(sceneColorTexture, uv + blur, 0.0).rgb +
                    0.25 * textureLod(sceneColorTexture, uv - blur, 0.0).rgb;
                return vec4(color, confidence);
            }
        }
        previous = distance;
        previousInFront = inFront;
    }
    return vec4(0.0);
}

vec3 waterReflection(vec3 position, vec3 ray, float roughness) {
    vec4 hit = traceWaterReflection(position, ray, roughness);
    if (hit.a >= 0.999) return hit.rgb;
    vec3 sunlight = ubo.sunLightColor.rgb * ubo.sunLightDirection.w;
    vec3 sun = normalize(ubo.sunLightDirection.xyz);
    vec3 skyRay = normalize(vec3(ray.x, max(ray.y, 0.0), ray.z));
    vec3 sky = integrateSkyAtmosphere(daylightWorldPosition(position).y, skyRay, sun, sunlight, 6).inscatter;
    return mix(sky, hit.rgb, hit.a);
}

float waterFresnel(vec3 normal, vec3 viewDirection) {
    float grazing = 1.0 - clamp(dot(normal, viewDirection), 0.0, 1.0);
    return 0.02 + 0.98 * pow(grazing, 5.0);
}

#endif
