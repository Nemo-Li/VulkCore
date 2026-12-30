#include "field_space.glsl"
#include "sun_shadow.glsl"
#include "scene_fog.glsl"
#ifdef FLOWER_DISCS
#include "meadow_flower_disc.glsl"
#endif

layout(location = 0) in vec2 vAt;
layout(location = 1) in float vPart;
layout(location = 2) in float vKind;
layout(location = 3) in float vLit;
#ifdef FLOWER_DISCS
layout(location = 4) in float vBlur;
#endif
layout(location = 5) in vec3 vFoot;
layout(location = 6) in vec3 vTip;
layout(location = 7) in vec3 vHeart;
layout(location = 8) in vec3 vWorld;
layout(location = 9) in vec3 vLamp;
layout(location = 12) in vec3 shadowPosition;
layout(location = 13) in vec3 shadowNormal;
layout(location = 0) out vec4 outColor;

vec3 flowerPaint() {
    float along = clamp(vAt.y, 0.0, 1.0);
    if (vPart < 0.5) return mix(vFoot, vTip, along);

#ifdef FLOWER_DISCS
    return flowerDisc(vAt, vKind, vBlur, vFoot, vTip, vHeart);
#else
    bool blue = vKind > 1.5 && vKind < 2.5;
    if (vPart >= 1.5) {
        return mix(vHeart * vec3(1.0, 1.12, 1.4), vHeart * 0.72, smoothstep(0.25, 1.0, length(vAt)));
    }

    // Fine veins, a crease down the middle and a pale lip.
    float fade = vKind < 0.5 ? 0.45 : blue ? 0.34 : 0.62;
    vec3 paint = mix(vFoot, vTip, smoothstep(0.0, fade, along));
    float vein = abs(fract(vAt.x * 2.5 + 0.5) - 0.5) * 2.0;
    paint *= 1.0 - 0.10 * descending(0.35, 0.0, vein) * (1.0 - along * 0.6)
                 - 0.10 * descending(0.16, 0.0, abs(vAt.x)) * (1.0 - along);
    paint = mix(paint, vec3(1.0, 0.98, 0.92), 0.16 * smoothstep(0.70, 1.0, along));
    if (vKind > 3.5) {
        paint = mix(paint, vec3(1.0, 0.66, 0.16), 0.55 * smoothstep(0.72, 1.0, along));
    }
    if (!gl_FrontFacing) {
        float green = 0.45 * (1.0 - smoothstep(0.0, 0.45, along));
        paint = mix(paint * 0.80, vec3(0.36, 0.52, 0.14), green);
    }
    return paint;
#endif
}

void main() {
    vec3 paint = flowerPaint();
    float visibility = sunVisibility(shadowPosition, normalize(shadowNormal));
    float light = mix(vPart < 0.5 ? 0.0 : 0.20, 1.0, visibility) * clamp(vLit, 0.0, 1.0);
    // Thin petals transmit some light when viewed against the sun.
    float towardSun = max(0.0, dot(normalize(vWorld - fieldEye()), uSun));
    float through = pow(towardSun, 3.0) * visibility * step(0.5, vPart);
    vec3 color = sunlit(paint, light) + paint * vLamp + paint * through * 0.35;
    vec3 scene = (ubo.model * vec4(vWorld, 1.0)).xyz;
    outColor = vec4(paintedTerrain() ? applySceneFog(color, sceneFogAt(scene, true)) : fieldHaze(color, vWorld), 1.0);
}
