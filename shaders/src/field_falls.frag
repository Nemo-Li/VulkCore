#version 450
#extension GL_GOOGLE_include_directive : require
#include "meadow_air.glsl"

layout(location = 0) in vec2 flow;
layout(location = 1) in float height;
layout(location = 0) out vec4 outColor;

void main() {
    // Time of flight grows with the square root of the drop.
    float phase = sqrt(flow.y + 1.0) * 3.4 - ubo.time.w * 2.1;
    float strand = 0.6 * fieldNoise(vec2(flow.x * 3.2 + 4.0, phase * 0.55))
                 + 0.4 * fieldNoise(vec2(flow.x * 7.0, phase * 1.1 + 9.0));
    float drift = (fieldNoise(vec2(phase * 0.8, 2.0)) - 0.5) * 0.35;
    float rim = 1.0 - smoothstep(0.45, 1.0, abs(flow.x + drift));
    float body = rim * smoothstep(0.18, 0.55, strand + 0.25 * rim) * smoothstep(0.0, 1.5, flow.y);
    vec3 water = mix(vec3(0.40, 0.66, 0.84), vec3(0.93, 0.98, 1.0), smoothstep(0.30, 0.75, strand));
    float mist = exp(-max(0.0, height - 9.0) / 11.0);
    outColor = vec4(mix(water, uMist, mist), body * 0.88 * (1.0 - 0.75 * mist));
}
