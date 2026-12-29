#version 450
#extension GL_GOOGLE_include_directive : require
#define FIELD_VERTEX
#include "field_space.glsl"

layout(location = 0) in vec3 position;
layout(location = 3) in float coverage; // 1 under the rock, 0 along the outer rim
layout(location = 7) in mat4 instance;
layout(location = 11) in float height;

layout(location = 0) out float darkness;

void main() {
    vec2 at = (instance * vec4(position, 1.0)).xz;
    // Extend the outer edge away from the sun.
    at += vec2(0.845, -0.535) * (1.0 - coverage) * 0.10 * min(1.0, height);
    float hills = smoothstep(25.0, 34.0, length(at));
    float distanceToEye = distance(fieldEye().xz, at);

    // The terrain sits 12 mm below the datum. Lift the contact shadow a
    // little more on distant slopes where the ground triangles are larger.
    float y = elevation(at) - 0.008 + 0.0004 * distanceToEye + 0.05 * hills;
    darkness = coverage * (0.45 + 0.55 * smoothstep(0.05, 0.30, height))
             * mix(1.0, 0.45, hills) * (1.0 - smoothstep(60.0, 90.0, distanceToEye));
    gl_Position = ubo.projection * fieldView() * vec4(at.x, y, at.y, 1.0);
}
