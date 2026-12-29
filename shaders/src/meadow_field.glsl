#ifndef VULKCORE_MEADOW_FIELD_GLSL
#define VULKCORE_MEADOW_FIELD_GLSL
#include "scene_frame.glsl"

// Land, grass and flowers sample the same linear cover image. See
// assets/anime_meadow/LICENSE.txt for the original field algorithms.
layout(set = 0, binding = 9) uniform sampler2D meadowCover;

vec3 coverAt(vec2 p) {
    float reach = max(abs(p.x), abs(p.y));
    const vec3 turf = vec3(0.0, 0.55, 0.7);
    if (reach >= 63.0) return turf;
    vec3 mask = textureLod(meadowCover, p / 128.0 + 0.5, 0.0).rgb;
    mask.r = clamp(mask.r + ubo.terrainStyle.z, 0.0, 1.0);
    return mix(mask, turf, smoothstep(54.0, 63.0, reach));
}

vec3 greenAt(vec2 p, float tone) {
    return mix(vec3(0.1500, 0.4179, 0.0545), vec3(0.4020, 0.6376, 0.0844), smoothstep(0.28, 0.72, tone));
}

float pathX(float z) {
    return 2.6 * sin(z * 0.11 + 0.9) + 0.9 * sin(z * 0.27 + 2.0);
}

// Same datum and relief as Meadow::height, in metres.
float landHeight(vec2 p) {
    float radius = length(p);
    if (radius < 25.0) return 10.0;
    float a = atan(p.y, p.x);
    float valley = 0.22 + 0.78 * smoothstep(4.0, 19.0, abs(p.x - pathX(p.y)));
    float roll = 2.3 + 1.5 * sin(p.x * 0.085 + 1.1) * cos(p.y * 0.075 - 0.4)
                     + 0.9 * sin(p.x * 0.05 - p.y * 0.07 + 2.0);
    float hills = 9.0 + 5.0 * sin(a * 3.0 + 0.8) + 3.5 * sin(a * 5.0 + 2.0) + 2.0 * sin(a * 11.0 + 0.3);
    return 10.0 + ubo.terrainStyle.y * (smoothstep(25.0, 52.0, radius) * roll * valley
        + smoothstep(48.0, 135.0, radius) * hills * (0.35 + 0.65 * valley));
}
#endif
