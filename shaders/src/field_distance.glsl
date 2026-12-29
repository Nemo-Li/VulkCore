#ifndef VULKCORE_FIELD_DISTANCE_GLSL
#define VULKCORE_FIELD_DISTANCE_GLSL
#include "field_space.glsl"

// Blend through the atan seam so the mist and hill textures wrap continuously.
float horizonNoise(float azimuth, float frequency, float drift, float row) {
    float sample0 = fieldNoise(vec2(azimuth * frequency + drift, row));
    if (azimuth >= -2.4) return sample0;
    float sample1 = fieldNoise(vec2((azimuth + 6.2831853) * frequency + drift, row));
    return mix(sample0, sample1, smoothstep(2.4, 3.0, -azimuth));
}

const vec3 horizonTint = vec3(0.30, 0.22, 0.10);

float horizonGlow(vec3 direction) {
    return pow(max(0.0, dot(direction, uSun)), 5.0);
}

// Use the same moving fog boundary for ridge geometry and tree silhouettes.
vec3 distantHaze(vec3 color, vec3 world) {
    vec3 ray = world - fieldEye();
    float d = max(length(ray), 0.001);
    float glow = horizonGlow(ray / d);
    vec3 tint = horizonTint * glow;
    float amount = mix(0.34, 0.80, smoothstep(235.0, 365.0, d)) + 0.10 * glow;
    color = mix(color, vec3(0.150, 0.440, 0.670) + tint, amount);

    float azimuth = atan(ray.x, -ray.z);
    float roll = 0.65 * horizonNoise(azimuth, 9.0, ubo.time.w * 0.020, d * 0.03)
               + 0.35 * horizonNoise(azimuth, 26.0, -ubo.time.w * 0.035, d * 0.05 + world.y * 0.10);
    float fog = exp(-max(0.0, world.y - 4.0 - 14.0 * roll) / 15.0);
    fog *= mix(0.92, 1.0, smoothstep(250.0, 340.0, d));
    return mix(color, uMist + tint, fog);
}
#endif
