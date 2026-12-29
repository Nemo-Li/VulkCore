#version 450

layout(location = 0) in vec2 vOffset;
layout(location = 1) in vec3 vGlow;
layout(location = 0) out vec4 outColor;

void main() {
    vec2 edge = clamp(1.0 - abs(vOffset), 0.0, 1.0);
    float radius = length(vOffset);
    float rays = pow(edge.x, 14.0) * pow(edge.y, 1.8) + pow(edge.y, 14.0) * pow(edge.x, 1.8);
    float core = pow(max(0.0, 1.0 - radius * 2.2), 2.0);
    float halo = pow(max(0.0, 1.0 - radius), 3.0) * 0.22;
    vec3 glow = vGlow * (rays * 1.3 + halo) + (vGlow * 0.4 + 0.6) * core * 1.6;
    outColor = vec4(glow, 0.0);
}
