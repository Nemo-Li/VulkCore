#version 450
#extension GL_GOOGLE_include_directive : require
#include "field_distance.glsl"

layout(location = 0) in vec3 world;
layout(location = 1) in vec3 surface;
layout(location = 2) in vec2 face; // height of cliff base + 10, face seed. Turf uses zero height.
layout(location = 0) out vec4 outColor;

vec3 cliff(vec3 n, float sun) {
    // Two sets of vertical brush strokes follow the tangent of each rock face.
    float along = dot(world.xz, normalize(vec2(-n.z, n.x) + 0.0001));
    float stroke = fieldNoise(vec2(along * 0.55 + face.y * 9.0, world.y * 0.045));
    float dry = fieldNoise(vec2(along * 1.7 + face.y * 5.0, world.y * 0.11));
    float light = smoothstep(-0.05, 0.42, sun + (stroke - 0.5) * 0.30 + (dry - 0.5) * 0.16);
    vec3 rock = mix(vec3(0.300, 0.360, 0.420), vec3(0.560, 0.590, 0.580), stroke * 0.6 + dry * 0.4);
    float sky = 0.92 + 0.42 * dot(n, vec3(0.535, 0.0, 0.845)) + 0.12 * n.y;
    vec3 color = sunlit(rock, light) * mix(sky, 1.0, light * 0.7);
    float groundFog = exp(-max(0.0, world.y - face.x + 10.0) / 8.0);
    return mix(color, uMist, groundFog * 0.80);
}

vec3 slope(float sun) {
    float r = length(world.xz);
    float azimuth = atan(world.x, -world.z);
    float woods = 0.55 * horizonNoise(azimuth, r * 0.030, 0.0, world.y * 0.11 + r)
                + 0.30 * horizonNoise(azimuth, r * 0.10, 0.0, world.y * 0.24 + 5.0)
                + 0.15 * horizonNoise(azimuth, r * 0.42, 0.0, world.y * 0.6);
    vec3 turf = mix(vec3(0.360, 0.600, 0.110), vec3(0.120, 0.360, 0.120), smoothstep(0.50, 0.58, woods));
    return sunlit(turf, smoothstep(-0.10, 0.62, sun));
}

void main() {
    vec3 n = normalize(surface);
    float sun = dot(n, uSun);
    vec3 color = face.x > 0.5 ? cliff(n, sun) : slope(sun);
    outColor = vec4(distantHaze(color, world), 1.0);
}
