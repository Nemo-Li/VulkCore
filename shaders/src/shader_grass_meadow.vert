#version 450
#extension GL_GOOGLE_include_directive : require
#include "meadow_blades.glsl"

layout(location = 0) in vec4 tuft; // patch-local XZ, yaw, seed
layout(push_constant) uniform MaterialPushConstants {
    mat4 nodeTransform;
    vec4 baseColor;
    uint textureFlags;
    float metallic;
    float roughness;
    float opacity;
    vec4 waterFlow;
    vec4 waterSurface;
} material;

void main() {
    // kGrassIndexBuffer uses seven 3-row blades for the near tuft and six
    // 1-row blades for the far one. Both strips end at a single point.
    bool close = material.waterSurface.w < 0.5;
    int vertices = close ? 7 : 3;
    int b = gl_VertexIndex / vertices;
    int index = gl_VertexIndex % vertices;
    float side = index == vertices - 1 ? 0.0 : float(index & 1) * 2.0 - 1.0;
    float t = float(index / 2) / (close ? 3.0 : 1.0);
    float angle = float(b) * 2.399 + 0.4;
    float r = (close ? 0.17 : 0.42) * sqrt((float(b) + 0.35) / (close ? 7.0 : 6.0));
    vec4 blade = vec4(r * vec2(cos(angle), sin(angle)), angle * 1.7, fract(float(b) * 0.618 + 0.13));
    vec4 fade = close ? vec4(0.0, 0.0, 15.2, 19.0) : vec4(9.4, 13.0, 43.2, 54.0);
    grassTuft(vec2(side, t), blade, tuft, close ? 34.0 : 96.0, fade,
              close ? 0.021 : 0.060, (close ? 0.62 : 0.66) * material.waterSurface.x,
              ubo.model * material.nodeTransform);
}
