#ifndef VULKCORE_MEADOW_GRASS_GLSL
#define VULKCORE_MEADOW_GRASS_GLSL
#include "meadow_air.glsl"

// Shared palette and motion from anime-meadow (assets/anime_meadow/LICENSE.txt).
vec3 greenAt(vec2 p, float tone) {
    return mix(vec3(0.1500, 0.4179, 0.0545), vec3(0.4020, 0.6376, 0.0844), smoothstep(0.28, 0.72, tone));
}

float windGust(vec2 at) {
    return smoothstep(0.42, 0.86, noise2(at * 0.085 - ubo.time.w * vec2(0.62, 0.24)));
}

vec2 tremble(vec2 at, float seed) {
    return vec2(sin(ubo.time.w * 2.3 + at.x * 1.3 + seed * 6.0),
                cos(ubo.time.w * 2.0 + at.y * 1.5 + seed * 5.0));
}

float grassTone(float tone, float seed) {
    return clamp(tone * 0.7 + (seed - 0.5) * 0.7 + 0.12, 0.0, 1.0);
}

vec3 bladeTip(float tone, float seed, float gust, float bent) {
    vec3 tipColor = mix(vec3(0.3005, 0.6172, 0.0742), vec3(0.5583, 0.8632, 0.1301), grassTone(tone, seed));
    float pale = clamp(gust * 0.5 + bent * 0.1, 0.0, 0.7) * (0.6 + 0.4 * seed);
    return mix(tipColor, vec3(0.78, 0.98, 0.33), pale);
}

vec3 bladePaint(vec3 root, vec3 tip, float up, float thin) {
    return mix(root, tip, smoothstep(0.05, 0.95, up) * (1.0 - thin * 0.55));
}
#endif
