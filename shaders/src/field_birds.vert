#version 450
#extension GL_GOOGLE_include_directive : require
#define FIELD_VERTEX
#include "field_space.glsl"

layout(location = 0) in vec3 position;
layout(location = 7) in vec4 aBird; // forward, height, lateral offset, seed
layout(location = 9) in vec4 aFlock; // world orbit and phase on tiled terrain
layout(location = 0) out float vTip;
layout(location = 1) out float vFade;

void main() {
    // The flock circles above the far hills.
    float time = ubo.time.w;
    vec4 orbit = paintedTerrain() ? aFlock : vec4(-8.0, 27.0, -96.0, 0.0);
    float angle = time * 0.10 + 1.2 + orbit.w;
    vec3 flock = orbit.xyz + vec3(cos(angle) * 46.0, 3.0 * sin(angle * 1.7), sin(angle) * 27.6);
    vFade = paintedTerrain() ? descending(190.0, 135.0, distance(fieldEye(), flock)) : 1.0;
    vec3 forward = normalize(vec3(-sin(angle), 0.0, cos(angle) * 0.6));
    vec3 across = normalize(cross(forward, vec3(0.0, 1.0, 0.0)));

    // Each bird alternates between flapping and gliding.
    float offset = aBird.w * 43.0;
    float beat = smoothstep(-0.25, 0.35, sin(time * 0.8 + offset));
    float phase = time * (8.0 + 2.0 * aBird.w) + offset;
    vec3 motion = vec3(sin(time * 0.5 + offset) * 0.5,
                       aBird.y + sin(time * 0.7 + offset * 2.0) * 0.45 - beat * 0.05 * sin(phase),
                       cos(time * 0.4 + offset) * 0.5);
    vec3 center = flock + forward * aBird.x + across * aBird.z + motion;

    // Local x spans both wings, local y runs along the chord.
    float span = abs(position.x);
    float chord = 0.20 * pow(max(0.0, 1.0 - span), 0.55) + 0.13 * exp(-span * span * 160.0);
    float sweep = -0.20 * smoothstep(0.35, 1.0, span) + 0.05 * smoothstep(0.0, 0.35, span);
    float lift = (0.22 + beat * 0.55 * sin(phase)) * span
               - (0.18 + beat * 0.30 * sin(phase - 0.9)) * span * span;
    float body = 1.0 + 1.2 * exp(-span * span * 400.0);
    vec3 wing = across * position.x * 0.98 + forward * (position.y * chord * body + sweep)
              + vec3(0.0, lift, 0.0);

    vTip = span;
    gl_Position = ubo.projection * fieldView() * vec4(center + wing * (1.45 + 0.3 * aBird.w), 1.0);
}
