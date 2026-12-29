#version 450
#extension GL_GOOGLE_include_directive : require
#define FIELD_VERTEX
#include "field_space.glsl"

layout(location=0) in vec3 position;

layout(location=7) in vec4 aSpot; // xz, seed, hue

layout(location=0) out vec3 vWorld;
layout(location=1) out vec3 vPetal;
layout(location=2) out vec2 vAt;
void main() {
    vAt = position.xy;
    vec2 at = aSpot.xy; float away = distance(fieldEye().xz, at);
    float size = 1.0 * smoothstep(38.0, 48.0, away) * (0.075 + 0.075 * fract(aSpot.z * 3.7)) * (1.0 + away * 0.006);
    vWorld = vec3(at.x, elevation(at) + 0.42 + 0.30 * aSpot.z, at.y);
    vPetal = aSpot.w < 0.50 ? vec3(0.93, 0.92, 0.84) : aSpot.w < 0.84 ? vec3(0.96, 0.74, 0.12) : vec3(0.36, 0.58, 0.95);
    if (size < 0.002) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; }
    vec3 look = normalize(fieldEye() - vWorld), across = normalize(cross(vec3(0.0, 1.0, 0.0), look)), up = cross(look, across);
    gl_Position = ubo.projection * fieldView() * vec4(vWorld + (across * position.x + up * position.y * 0.72) * size, 1.0);
}
