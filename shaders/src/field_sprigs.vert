#version 450
#extension GL_GOOGLE_include_directive : require
#include "meadow_blades.glsl"

layout(location = 0) in vec3 position;
layout(location = 3) in vec4 blade;
layout(location = 7) in vec4 spot; // XYZ, seed
layout(location = 8) in vec3 form; // signed height, width, yaw

void main() {
    vec2 at = spot.xz + rotateBlade(blade.xy, form.z) * form.y;
    vec3 base = vec3(at.x, spot.y - 0.012, at.y);
    float reach = distance(fieldEye().xz, at) / max(1.0, abs(form.x) * 4.5);
    float size = descending(58.0, 40.0, reach) * smoothstep(0.30, 1.1, distance(fieldEye(), vec3(at.x, spot.y, at.y)));
    if (size < 0.03) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }

    float seed = fract(spot.w + blade.w * 7.31);
    float height = abs(form.x) * (0.70 + 0.60 * seed) * size;
    float yaw = blade.z + form.z;
    vec2 right = vec2(cos(yaw), sin(yaw));
    vec2 push = (at - spot.xz) / max(form.y, 0.01) * 0.75
              + vec2(0.86, 0.34) * windGust(at) * 0.35 + tremble(at, seed) * 0.06 + partGrass(at, 0.7);
    bladeVertex(position.xy, base, right, push, 0.10 * height + 0.004, height,
                0.22 * min(1.6, dot(push, push)), 0.05, ubo.model);

    float tone = coverAt(at).y;
    float top = step(form.x, 0.0);
    rootColor = mix(greenAt(at, tone) * 0.80, vec3(0.110, 0.270, 0.035), top);
    tipColor = mix(vec3(0.300, 0.620, 0.075), vec3(0.560, 0.860, 0.130), grassTone(tone, seed));
    tipColor = mix(tipColor, vec3(0.420, 0.620, 0.110), top);
    thin = 0.0;
}
