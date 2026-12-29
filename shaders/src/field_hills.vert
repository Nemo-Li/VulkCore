#version 450
#extension GL_GOOGLE_include_directive : require
#include "meadow_blades.glsl"

layout(location = 0) in vec3 position;
layout(location = 3) in vec4 blade;
layout(location = 7) in vec4 tuft;

void main() {
    grassTuft(position.xy, blade, tuft, 400.0, vec4(38.9, 54.0, 140.0, 175.0),
              0.105, 0.85, ubo.model);
}
