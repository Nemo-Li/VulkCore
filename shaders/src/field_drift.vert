#version 450
#extension GL_GOOGLE_include_directive : require
#define FIELD_VERTEX
#include "field_space.glsl"

layout(location = 0) in vec3 position;
layout(location = 7) in vec4 aSpot; // normalized position in the patch, seed
layout(location = 8) in vec4 aParticle; // kind, size, optional height of crown
layout(location = 9) in vec4 aTree; // tree root and crown radius, zero for wind patch

layout(location = 11) in vec4 aCrownTint;

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec3 vWorld;
layout(location = 2) out float vKind;
layout(location = 3) out float vLit;
layout(location = 4) out float vShow;
layout(location = 5) out vec3 vTint;

vec3 rotateAround(vec3 v, vec3 axis, float angle) {
    float c = cos(angle), s = sin(angle);
    return v * c + cross(axis, v) * s + axis * dot(axis, v) * (1.0 - c);
}

void main() {
    const vec3 wind = vec3(0.93, 0.0, 0.37);
    const float width = 24.0;
    const float height = 6.4;
    float kind = aParticle.x;
    float size = aParticle.y;
    float time = ubo.time.w;
    float seed = aSpot.w;
    float phase = seed * 6.2832;
    float variation = fract(seed * 7.31);
    bool pollen = kind > 3.5;
    bool seedling = kind > 2.5 && !pollen;
    vec3 eye = fieldEye();

    // Wrap the wind-driven patch ahead of the camera. Fade particles near
    // each boundary before they reappear on the opposite side.
    float speed = pollen ? 0.22 + 0.20 * variation
                : seedling ? 0.55 + 0.35 * variation : 1.05 + 0.75 * variation;
    float fall = pollen ? 0.0 : seedling ? -0.05 : 0.13 + 0.10 * variation;
    float curl = time * (pollen ? 0.5 + 0.5 * variation : 1.1 + 0.8 * variation) + phase;
    float amplitude = seedling ? 0.16 : 0.30;
    vec3 center = aSpot.xyz * vec3(width, height, width)
                + wind * (speed * time + 0.5 * sin(time * 0.43 + phase))
                + vec3(-0.37 * cos(curl), 0.0, 0.93 * cos(curl)) * amplitude;
    vec2 mid = eye.xz + (fieldMid().xz - eye.xz) * 0.72;
    vec2 patchOffset = fract((center.xz - mid) / width + 0.5) - 0.5;
    center.xz = mid + patchOffset * width;
    float level = fract((center.y - fall * time) / height);
    float rim = descending(0.5, 0.40, max(abs(patchOffset.x), abs(patchOffset.y)))
              * smoothstep(0.0, 0.10, level) * descending(1.0, 0.86, level);
    float altitude = pollen ? level * 0.42 : seedling ? level * 0.60 : level;
    bool fromTree = paintedTerrain() && aTree.w > 0.0;
    if (fromTree) {
        // Start inside this crown and fade before reaching the ground.
        float age = fract(time / (6.0 + 4.0 * variation) + seed);
        vec2 branch = vec2(cos(phase), sin(phase)) * aTree.w * (0.36 + 0.52 * variation);
        center.xz = aTree.xz + branch + wind.xz * age * (2.0 + 2.5 * variation)
                  + vec2(sin(curl), cos(curl * 1.1)) * 0.55;
        center.y = mix(aTree.y + aParticle.z, driftHeight(center.xz), age) + 0.22 * sin(curl);
        rim = smoothstep(0.0, 0.08, age) * descending(1.0, 0.84, age)
            * descending(31.0, 22.0, distance(eye.xz, aTree.xz));
    } else {
        float ground = paintedTerrain() ? driftHeight(center.xz) : elevation(center.xz);
        center.y = ground + 0.30 + altitude * height + sin(curl) * amplitude * 0.8;
    }
    float away = distance(eye, center);
    float visibility = rim * smoothstep(0.9, 2.4, away);
    if (visibility < 0.01) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }

    mat4 view = fieldView();
    vec3 offset;
    vLit = 1.0;
    if (pollen) {
        // Camera-facing grains catch the light as they turn.
        float wink = pow(0.5 + 0.5 * sin(time * (1.3 + 1.6 * variation) + phase * 5.0), 6.0);
        float towardSun = pow(max(0.0, dot(normalize(center - eye), uSun)), 2.0);
        vLit = (0.26 + 1.15 * wink) * (0.75 + 1.1 * towardSun);
        mat3 axes = transpose(mat3(ubo.view));
        float width = size * (0.7 + 0.8 * wink) * (1.0 + 0.05 * away);
        // Keep the core from vanishing between pixels in the wide gameplay view.
        if (paintedTerrain()) width = max(width, away * (0.006 + 0.004 * wink));
        offset = (axes[0] * position.x + axes[1] * position.y) * width;
    } else if (seedling) {
        vec3 toEye = normalize(vec3(eye.x - center.x, 0.0, eye.z - center.z));
        vec3 side = vec3(toEye.z, 0.0, -toEye.x);
        vec3 up = normalize(vec3(0.0, 1.0, 0.0) + side * 0.30 * sin(time * 0.9 + phase) + wind * 0.22);
        offset = (normalize(cross(up, toEye)) * position.x + up * (position.y - 0.2)) * size * visibility;
    } else {
        // Leaves and petals spin along their length while the long axis dips.
        float yaw = time * (0.5 + 0.5 * variation) * (seed > 0.5 ? 1.0 : -1.0) + phase * 3.0;
        float dip = 0.55 * sin(time * 1.3 + phase * 2.0);
        vec3 along = vec3(cos(yaw) * cos(dip), sin(dip), sin(yaw) * cos(dip));
        vec3 normal = normalize(cross(along, vec3(-sin(yaw), 0.0, cos(yaw))));
        normal = rotateAround(normal, along, time * (1.4 + 1.5 * variation) + phase);
        vec3 across = cross(along, normal);
        float curvature = kind > 1.5 ? 0.55 : 0.30;
        float bend = curvature * position.y * position.y + abs(position.x) * 0.45 * curvature;
        offset = (across * position.x + along * position.y + normal * bend) * size * visibility;
        float facing = dot(normal, uSun) * sign(dot(normal, eye - center));
        vLit = 0.72 + 0.34 * clamp(facing, -0.5, 1.0);
    }

    vKind = kind;
    vUv = vec2(position.x + 0.5, 0.5 - position.y);
    vShow = visibility;
    vTint = variation < 0.4 ? vec3(1.0)
          : variation < 0.7 ? vec3(1.0, 0.95, 0.80) : vec3(1.0, 0.90, 0.52);
    if (kind < 1.5) vTint = fromTree ? aCrownTint.rgb : vec3(0.0);
    vWorld = center + offset;
    gl_Position = ubo.projection * view * vec4(vWorld, 1.0);
}
