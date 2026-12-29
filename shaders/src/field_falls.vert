#version 450
#extension GL_GOOGLE_include_directive : require
#define FIELD_VERTEX
#include "field_space.glsl"

layout(location = 0) in vec3 position;
layout(location = 2) in vec2 coordinates;

layout(location = 0) out vec2 flow; // signed distance across the sheet, metres below the crest
layout(location = 1) out float height;

void main() {
    flow = coordinates;
    height = position.y;
    gl_Position = ubo.projection * fieldView() * vec4(position, 1.0);
}
