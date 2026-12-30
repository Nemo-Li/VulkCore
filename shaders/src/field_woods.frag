#version 450
#extension GL_GOOGLE_include_directive : require
#include "field_distance.glsl"

layout(location = 0) in vec2 local;
layout(location = 1) in vec3 world;
layout(location = 2) flat in float seed;
layout(location = 0) out vec4 outColor;

#include "meadow_woods.glsl"

void main() {
    float light;
    float edge = woodlandEdge(local, seed, light);
    float alpha = clamp(0.5 - edge / max(fwidth(edge), 0.001), 0.0, 1.0);
    if (alpha < 0.2) discard;
    vec3 color = woodlandPaint(light);
    outColor = vec4(distantHaze(color, world), alpha);
}
