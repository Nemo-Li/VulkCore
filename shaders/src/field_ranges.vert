#version 450
#extension GL_GOOGLE_include_directive : require
#define FIELD_VERTEX
#include "field_space.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 3) in vec4 look;

layout(location = 0) out vec3 world;
layout(location = 1) out vec3 surface;
layout(location = 2) out vec2 face;

void main() {
    world = position;
    surface = normal;
    face = look.xy;
    gl_Position = ubo.projection * fieldView() * vec4(position, 1.0);
}
