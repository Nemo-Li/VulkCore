#define FIELD_VERTEX
#include "field_space.glsl"
#include "field_bloom.glsl"

layout(location = 0) in vec3 position;
layout(location = 2) in vec2 aPart; // stem, petal or center, then strip index
layout(location = 7) in vec4 aRoot; // world xz, seed, species
layout(location = 8) in vec4 aForm; // extra height, size, rotation, hue

layout(location = 0) out vec2 vAt;
layout(location = 1) out float vPart;
layout(location = 2) out float vKind;
layout(location = 3) out float vLit;
#ifdef FLOWER_DISCS
layout(location = 4) out float vBlur;
#endif
layout(location = 5) out vec3 vFoot;
layout(location = 6) out vec3 vTip;
layout(location = 7) out vec3 vHeart;
layout(location = 8) out vec3 vWorld;
layout(location = 9) out vec3 vLamp;
layout(location = 12) out vec3 shadowPosition;
layout(location = 13) out vec3 shadowNormal;

void flowerColors(float kind, float hue) {
    if (kind < 0.5) {
        vFoot = vec3(0.86, 0.94, 0.72);
        vTip = mix(vec3(1.15, 1.15, 1.10), vec3(1.15, 1.09, 0.99), hue);
        vHeart = vec3(1.25, 0.66, 0.03);
    } else if (kind < 1.5) {
        vFoot = vec3(1.15, 0.66, 0.02);
        vTip = mix(vec3(1.12, 0.84, 0.07), vec3(1.12, 0.94, 0.24), hue);
        vHeart = vec3(1.05, 0.58, 0.02);
    } else if (kind < 2.5) {
        vFoot = vec3(0.72, 0.90, 1.08);
        vTip = mix(vec3(0.15, 0.46, 1.08), vec3(0.28, 0.64, 1.12), hue);
        vHeart = vec3(1.20, 0.90, 0.16);
    } else if (kind < 3.5) {
        vFoot = mix(vec3(1.10, 0.84, 0.26), vec3(1.10, 0.66, 0.17), hue);
        vTip = mix(vec3(1.12, 1.02, 0.70), vec3(1.12, 0.88, 0.46), hue);
        vHeart = vec3(1.02, 0.56, 0.06);
    } else {
        vFoot = vec3(0.90, 0.07, 0.015);
        vTip = mix(vec3(1.25, 0.28, 0.03), vec3(1.25, 0.46, 0.06), hue);
        vHeart = vTip;
    }
}

vec3 inFlowerPlane(vec3 normal, vec2 point) {
    vec3 tangent = normalize(cross(normal, vec3(0.31, 0.12, 0.94)));
    return tangent * point.x + cross(normal, tangent) * point.y;
}

#ifndef FLOWER_DISCS
// Each strip forms one floret, spiraling up the top of the stem.
vec3 spikeFloret(vec3 base, vec2 lean, float height, float size) {
    float along = position.y;
    float across = position.x;
    float level = aPart.y / 9.0;
    float variation = fract(aRoot.z * 13.7 + aPart.y * 0.618);
    float angle = aPart.y * 2.39996 + aForm.z;
    vec3 axis = normalize(vec3(lean.x, 1.1, lean.y));
    vec3 radial = normalize(cross(axis, vec3(cos(angle), 0.0, sin(angle))));
    vec3 side = cross(axis, radial);
    float extent = size * mix(1.0, 0.72, level) * (0.85 + 0.3 * variation);
    float profile = 0.42 * sin(3.1416 * pow(clamp(along, 0.0, 1.0) * 0.96 + 0.02, 0.72))
                  * (1.0 - 0.2 * along);
    float curl = mix(0.45, 1.32, level) + (variation - 0.5) * 0.3 + 0.55 * along * along;
    vec3 direction = radial * cos(curl) + axis * sin(curl);
    vec3 back = axis * cos(curl) - radial * sin(curl);
    vLit = 0.78 + 0.22 * dot(normalize(back + radial * 0.4), uSun);
    return stemAt(base, lean, height, mix(0.60, 0.985, level)) + direction * along * extent
         + side * across * profile * extent * 0.55 + back * abs(across) * profile * extent * 0.25;
}

float petalProfile(float along, float baseWidth, float shoulder, float tipWidth) {
    return mix(baseWidth, 1.0, smoothstep(0.0, shoulder, along)) * (along > 0.95 ? tipWidth : 1.0);
}

vec3 petal(vec3 head, vec3 normal, float size) {
    // Ten strips make either ten daisy petals or five broad petals in halves.
    bool paired = vKind > 0.5;
    float index = paired ? floor(aPart.y * 0.5) : aPart.y;
    float across = position.x;
    float along = position.y;
    if (paired) {
        bool right = aPart.y - index * 2.0 > 0.5;
        across = (across + (right ? 1.0 : -1.0)) * 0.5;
    }
    vAt = vec2(across, along);
    float variation = fract(aRoot.z * 13.7 + index * 0.618);
    float angle = (index + (variation - 0.5) * 0.22) / (paired ? 5.0 : 10.0) * 6.28318 + aForm.z;
    float width, cup, profile;
    if (vKind < 0.5) {
        width = 0.20;
        cup = 0.10 + (variation - 0.5) * 0.35;
        profile = petalProfile(along, 0.45, 0.55, 0.50);
    } else if (vKind < 1.5) {
        width = 0.50;
        cup = 0.62;
        profile = petalProfile(along, 0.20, 0.62, 0.62);
    } else if (vKind < 2.5) {
        width = 0.49;
        cup = 0.16;
        profile = petalProfile(along, 0.24, 0.62, 0.55);
    } else {
        width = 0.46;
        cup = 0.30;
        profile = petalProfile(along, 0.16, 0.70, 0.80);
    }

    // Round broad petals or notch the center of the fourth species.
    float rim = vKind >= 2.5 ? -0.16 * (1.0 - abs(across)) * along : -0.10 * across * across * along;
    float reach = along * (1.0 + (paired ? rim : 0.0)) * (0.90 + 0.20 * variation);
    float radius = 0.13 + reach * 0.87;
    vec3 radial = inFlowerPlane(normal, vec2(cos(angle), sin(angle)));
    vec3 side = cross(normal, radial);
    float lift = cup * radius * radius * (1.0 - 0.35 * radius) + across * across * profile * width * 0.24
               - (vKind < 0.5 ? 0.10 * along * along : 0.0);
    vec3 bent = normalize(normal - radial * (2.0 * cup * radius) - side * across * 0.45);
    vLit = 0.70 + 0.30 * dot(bent, uSun);
    return head + size * (radial * radius + normal * lift + side * across * profile * width);
}
#endif

void main() {
    // Both draws sample the same roots and switch at the same per-flower distance.
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    vec3 eye = fieldEye();
    float away = distance(eye.xz, aRoot.xy);
    float transition = 5.6 + 1.2 * aRoot.z + 9.0 * step(3.5, aRoot.w);
    bool spike = aRoot.w > 3.5;
#ifdef FLOWER_DISCS
    if (away <= transition) return;
    float stemWidth = 0.0030 + 0.00032 * away;
    vBlur = 0.0;
#else
    if (away > transition || (spike && aPart.x > 1.5)) return;
    const float stemWidth = 0.0034;
#endif

    vec3 base, cover;
    vec2 lean;
    float height;
    if (!stand(aRoot, aForm, base, lean, height, cover)) return;
    vec3 head = stemAt(base, lean, height, 1.0);
    float size = aForm.y * smoothstep(0.30, 0.95, distance(eye, head))
               * (1.0 + 0.55 * smoothstep(8.0, 34.0, away));
    if (size < 0.002) return;

    vAt = position.xy;
    vPart = aPart.x;
    vKind = aRoot.w;
    vec3 look = normalize(eye - head);
    vec3 side = normalize(cross(vec3(0.0, 1.0, 0.0), look));
    if (vPart < 0.5) {
        float t = position.y * (spike ? 0.98 : 1.0);
        vWorld = stemAt(base, lean, height, t) + side * position.x * stemWidth * (1.0 - 0.45 * t);
        vFoot = greenAt(aRoot.xy, cover.y) * 0.85;
        vTip = vec3(0.30, 0.56, 0.09);
        vHeart = vec3(0.0);
        vLit = 1.0;
    } else {
        flowerColors(vKind, aForm.w);
        vec3 normal = faceAt(aRoot, aForm, lean);
#ifdef FLOWER_DISCS
        if (spike) {
            float t = 0.79 + position.y * 0.22;
            vWorld = stemAt(base, lean, height, t) + side * position.x * size * (0.40 - 0.10 * position.y);
        } else {
            // Tilt distant discs toward the camera so they remain visible edge on.
            normal = normalize(normal + look * (0.15 + 0.55 * smoothstep(9.0, 26.0, away)));
            vWorld = head + size * inFlowerPlane(normal, position.xy);
        }
        vLit = 0.72 + 0.28 * dot(normal, uSun);
        vBlur = smoothstep(13.0, 24.0, away);
#else
        if (vPart > 1.5) {
            float radius = length(position.xy);
            float width = vKind < 0.5 ? 0.30 : vKind < 1.5 ? 0.21 : 0.17;
            vec3 plane = inFlowerPlane(normal, position.xy);
            float dome = 0.10 + 0.13 * (1.0 - radius * radius);
            vWorld = head + size * (width * plane + normal * dome * width * 3.0);
            vLit = 0.80 + 0.20 * dot(normalize(normal + plane * 0.8), uSun);
        } else if (spike) {
            vWorld = spikeFloret(base, lean, height, size);
        } else {
            vWorld = petal(head, normal, size);
        }
#endif
    }

    // A single lighting sample at the foot keeps the flower in the grass shadow.
    mat4 view = fieldView();
    vec3 foot = (view * vec4(base + vec3(0.0, 0.06, 0.0), 1.0)).xyz;
    vec3 up = normalize((view * vec4(0.0, 1.0, 0.0, 0.0)).xyz);
    shadowPosition = sceneFromView(foot);
    shadowNormal = transpose(mat3(ubo.view)) * up;
    vLamp = lamplight(foot, up);
    gl_Position = ubo.projection * view * vec4(vWorld, 1.0);
}
