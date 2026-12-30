// Shared distant flower paint from anime-meadow (assets/anime_meadow/LICENSE.txt).
vec3 flowerDisc(vec2 vAt, float vKind, float vBlur, vec3 vFoot, vec3 vTip, vec3 vHeart) {
    bool blue = vKind > 1.5 && vKind < 2.5;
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
}
