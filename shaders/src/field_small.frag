#version 450
#extension GL_GOOGLE_include_directive : require
#include "field_space.glsl"

layout(location=0) out vec4 outColor;

layout(location=0) in vec3 vWorld;
layout(location=1) in vec3 vPetal;
layout(location=2) in vec2 vAt;
void main() {
    // Five petals round a yellow heart, once a flower is more than a few pixels large.
    float r = length(vAt), large = 1.0 - smoothstep(0.10, 0.22, fwidth(r));
    if (r > mix(0.86, 0.56 + 0.32 * abs(cos(2.5 * atan(vAt.y, vAt.x + 0.0001))), large)) discard;
    vec3 c = mix(vPetal * (0.84 + 0.18 * r), vec3(0.92, 0.60, 0.10), (1.0 - smoothstep(0.20, 0.28, r)) * large);
    outColor = vec4(fieldHaze(sunlit(c, 0.92), vWorld), 1.0);
}
