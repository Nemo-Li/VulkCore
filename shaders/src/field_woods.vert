#version 450
#extension GL_GOOGLE_include_directive : require
#define FIELD_VERTEX
#include "field_space.glsl"

layout(location = 0) in vec3 position;
layout(location = 7) in vec4 spot; // foot and height
layout(location = 8) in vec4 variation;

layout(location = 0) out vec2 local;
layout(location = 1) out vec3 world;
layout(location = 2) flat out float seed;

void main() {
    local = position.xy;
    seed = variation.x;
    vec2 toward = normalize(fieldEye().xz - spot.xz);
    vec3 side = vec3(toward.y, 0.0, -toward.x);
    float width = seed > 0.72 ? 0.62 : 1.05;
    world = spot.xyz + (side * local.x * width + vec3(0.0, local.y, 0.0)) * spot.w;
    gl_Position = ubo.projection * fieldView() * vec4(world, 1.0);
}
