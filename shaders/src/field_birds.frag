#version 450

layout(location = 0) in float vTip;
layout(location = 1) in float vFade;
layout(location = 0) out vec4 outColor;

void main() {
    vec3 body = vec3(0.115, 0.190, 0.290);
    vec3 tip = vec3(0.050, 0.095, 0.170);
    outColor = vec4(mix(body, tip, smoothstep(0.55, 0.95, vTip)), 0.9 * vFade);
}
