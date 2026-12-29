#version 450
#extension GL_GOOGLE_include_directive : require
#define FIELD_VERTEX
#include "field_space.glsl"

layout(location = 0) in vec3 position;
layout(location = 2) in vec2 falloff;

layout(location = 0) out vec3 world;
layout(location = 1) out vec2 bank; // opacity and relative height

void main() {
    world = position;
    bank = falloff;
    gl_Position = ubo.projection * fieldView() * vec4(position, 1.0);
}
