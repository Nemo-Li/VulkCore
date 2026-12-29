// Common tuft and sprig geometry. All lengths are in metres from the clearing.
// Adapted from anime-meadow grass.ts and meadow.ts (assets/anime_meadow/LICENSE.txt).
#define FIELD_VERTEX
#include "field_space.glsl"

layout(location = 0) out float up;
layout(location = 1) flat out vec3 rootColor;
layout(location = 2) flat out vec3 tipColor;
layout(location = 3) out vec3 world;
layout(location = 4) flat out vec3 shadowPosition;
layout(location = 5) flat out float thin;
layout(location = 6) flat out vec3 lamp;

vec2 rotateBlade(vec2 p, float yaw) {
    float c = cos(yaw), s = sin(yaw);
    return mat2(c, s, -s, c) * p;
}

float windGust(vec2 at) {
    return smoothstep(0.42, 0.86, noise2(at * 0.085 - ubo.time.w * vec2(0.62, 0.24)));
}

vec2 tremble(vec2 at, float seed) {
    return vec2(sin(ubo.time.w * 2.3 + at.x * 1.3 + seed * 6.0),
                cos(ubo.time.w * 2.0 + at.y * 1.5 + seed * 5.0));
}

vec2 partGrass(vec2 at, float radius) {
    if (ubo.playerPosition.w <= 0.5) return vec2(0.0);
    vec3 feet = walker();
    vec2 delta = at - feet.xz;
    float d = length(delta);
    return delta / max(d, 0.05) * descending(radius, 0.10, d) * descending(0.70, 0.20, feet.y);
}

float grassTone(float tone, float seed) {
    return clamp(tone * 0.7 + (seed - 0.5) * 0.7 + 0.12, 0.0, 1.0);
}

void bladeVertex(vec2 strip, vec3 base, vec2 right, vec2 push, float width, float height,
                 float dip, float lift, mat4 transform) {
    up = strip.y;
    vec3 p = base;
    p.xz += right * strip.x * width * (1.0 - pow(up, 1.6)) + push * (up * up * height);
    p.y += up * height * (1.0 - dip * up);
    // The whole blade samples the same lights and shadows at its foot.
    shadowPosition = (transform * vec4(base + fieldOrigin + vec3(0.0, lift, 0.0), 1.0)).xyz;
    lamp = meadowLamp(shadowPosition, vec3(0.0, 1.0, 0.0));
    vec4 scenePosition = transform * vec4(p + fieldOrigin, 1.0);
    world = daylightWorldPosition(scenePosition.xyz);
    gl_Position = ubo.projection * ubo.view * scenePosition;
}

// Each patch moves by full periods. A tuft stays fixed in the world until it
// has disappeared at the border. The fade ranges overlap the adjacent patch.
void grassTuft(vec2 strip, vec4 blade, vec4 tuft, float span, vec4 fade,
               float thickness, float height, mat4 transform) {
    vec2 mid = fieldMid().xz;
    vec2 centre = tuft.xy + span * floor((mid - tuft.xy) / span + 0.5);
    vec2 at = centre + rotateBlade(blade.xy, tuft.z);
    float seed = fract(tuft.w + blade.w * 7.31);
    float away = distance(fieldEye().xz, at);
    vec2 edge = abs(at - mid) * (2.0 / span);
    float size = descending(1.0, 0.86, max(edge.x, edge.y));
    if (fade.y > 0.0) size *= smoothstep(fade.x, fade.y, away + seed * 3.0);
    size *= descending(fade.w, fade.z, away + seed * 4.0);
    size *= smoothstep(0.35, 1.5, distance(fieldEye(), vec3(at.x, 0.25, at.y)));
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    if (size < 0.03 || length(at) >= ubo.terrainStyle.w) return;
    vec3 cover = coverAt(at);
    size *= descending(0.55, 0.42, cover.x + (seed - 0.5) * 0.16);
    if (size < 0.03) return;

    float high = height * (0.30 + 0.62 * cover.z) * (0.72 + 0.56 * seed) * size;
    vec3 base = vec3(at.x, elevation(at) - 0.02, at.y);
    float gust = windGust(at);
    vec2 push = vec2(0.86, 0.34) * (0.10 + 0.62 * gust) + tremble(at, seed) * (0.05 + 0.07 * gust);
    push += 1.25 * partGrass(at, 0.95);
    float yaw = blade.z + tuft.z;
    vec2 right = vec2(cos(yaw), sin(yaw));
    push += vec2(-right.y, right.x) * (0.16 + 0.34 * fract(seed * 5.7));
    float bent = length(push);
    push *= min(1.0, 1.25 / max(bent, 0.01));
    bent = min(1.25, bent);
    float width = thickness * (0.75 + 0.5 * fract(seed * 3.3));
    bladeVertex(strip, base, right, push, width, high, 0.36 * bent * bent, 0.06, transform);

    rootColor = greenAt(at, cover.y + (noise2(at * 0.55 + 4.0) - 0.5) * 0.22) * 0.90;
    tipColor = mix(vec3(0.3005, 0.6172, 0.0742), vec3(0.5583, 0.8632, 0.1301), grassTone(cover.y, seed));
    float pale = clamp(gust * 0.5 + bent * 0.1, 0.0, 0.7) * (0.6 + 0.4 * seed);
    tipColor = mix(tipColor, vec3(0.78, 0.98, 0.33), pale);
    thin = smoothstep(18.0, 60.0, away);
}
