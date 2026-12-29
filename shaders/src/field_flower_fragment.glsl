#include "field_space.glsl"
#include "sun_shadow.glsl"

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

    bool blue = vKind > 1.5 && vKind < 2.5;
#ifdef FLOWER_DISCS
    if (vKind > 3.5) {
        // Offset the two sides of the spike by half a floret.
        float y = clamp(vAt.y * 0.5 + 0.5, 0.0, 1.0);
        float phase = fract(y * 3.6 + step(0.0, vAt.x) * 0.5);
        float profile = pow(max(0.0, sin(3.1416 * pow(phase, 1.6))), 0.8);
        float width = (0.95 - 0.55 * y) * (0.42 + 0.58 * profile) * descending(1.0, 0.9, y);
        if (abs(vAt.x) > mix(width, 0.55, vBlur)) discard;
        vec3 paint = mix(vFoot, vTip, smoothstep(0.0, 0.55, y + abs(vAt.x) * 0.2));
        return mix(paint, vec3(1.0, 0.66, 0.16), 0.4 * smoothstep(0.7, 1.0, y));
    }

    // Soften the petal outlines into a single disc in the distance.
    float radius = length(vAt);
    float angle = atan(vAt.y, vAt.x);
    float frequency = vKind < 0.5 ? 5.0 : 2.5;
    float edge = 0.68 + 0.32 * pow(abs(cos(angle * frequency)), 0.5);
    if (radius > mix(edge, 0.92, vBlur)) discard;
    vec3 paint = mix(vFoot, vTip, smoothstep(0.15, blue ? 0.42 : 0.55, radius));
    paint *= mix(0.84 + 0.16 * edge, 0.93, vBlur);
    float center = radius + vBlur * 0.06 - (vKind < 0.5 ? 0.04 : -0.06);
    return mix(vHeart, paint, smoothstep(0.24, 0.32, center));
#else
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
    outColor = vec4(fieldHaze(color, vWorld), 1.0);
}
