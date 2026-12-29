#version 450

layout(location = 0) in float darkness;
layout(location = 0) out vec4 outColor;

void main() {
    outColor = vec4(0.006, 0.016, 0.018, 0.62 * smoothstep(0.0, 1.0, darkness));
}
