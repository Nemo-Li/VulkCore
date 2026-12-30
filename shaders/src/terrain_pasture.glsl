// Map the tiled world's linear grass tint onto the meadow palette. This field
// is continuous across chunks and shared by strips, triangle tufts and turf.
#include "meadow_grass.glsl"

float pastureTone(vec2 p, vec3 tint) {
    float region = fieldNoise(p * 0.029 + 7.2);
    float wash = fieldNoise(p * vec2(0.09, 0.15) + region);
    float streak = fieldNoise(p * vec2(0.38, 0.71) + 5.1);
    float warmth = (tint.r - tint.b) / max(0.01, tint.g);
    float map = clamp((tint.g - 0.035) * 3.5 + warmth - 0.20, -0.45, 0.45);
    return clamp(0.46 + map * 0.25 + (region - 0.5) * 0.48 +
                 (wash - 0.5) * 0.44 + (streak - 0.5) * 0.21, 0.0, 1.0);
}

vec3 pastureColor(vec2 p, float tone, float verge) {
    vec3 base = greenAt(p, tone);
    return mix(base, vec3(0.46, 0.46, 0.115), verge * 0.63);
}

// Warm light and cool fill, calibrated to the meadow but still responsive
// to authored sun / ambient changes and local gameplay lights.
vec3 pastureLight(vec3 paint, float light) {
    vec3 sky = uShade * ubo.ambientLight.rgb * ubo.ambientLight.a / vec3(0.54, 0.73, 0.94);
    vec3 sun = uSunTint * ubo.sunLightColor.rgb * ubo.sunLightDirection.w / vec3(2.08, 1.955, 1.581);
    return paint * mix(sky, sun, light);
}
