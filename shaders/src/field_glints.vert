#version 450
#extension GL_GOOGLE_include_directive : require
#define FIELD_VERTEX
#include "field_space.glsl"
#include "field_flight.glsl"

layout(location = 0) in vec3 position;
layout(location = 11) in vec4 aGlint; // kind, three random values
layout(location = 0) out vec2 vOffset;
layout(location = 1) out vec3 vGlow;

void main() {
    vOffset = position.xy * 2.0;
    // Only the persistent trail is visible in the fully grown field.
    if (aGlint.x < 1.5) {
        vGlow = vec3(0.0);
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }

    float lifetime = 1.0 + 0.7 * aGlint.z;
    float elapsed = mod(ubo.time.w + aGlint.y * lifetime, lifetime);
    float progress = elapsed / lifetime;
    Flight source = butterflyAt(ubo.time.w - elapsed);
    vec3 jitter = aGlint.yzw * 2.0 - 1.0;
    vec3 fall = vec3(0.05 * elapsed, -0.10 * elapsed - 0.05 * elapsed * elapsed, 0.02 * elapsed);
    vec3 center = source.center + (jitter * vec3(0.05, 0.03, 0.05) - source.forward * 0.05 + fall);

    float size = 0.085 * (0.6 + 0.6 * aGlint.w) * smoothstep(0.0, 0.12, progress)
               * descending(1.0, 0.45, progress) * fadeNearEye(center);
    float pulse = 0.55 + 0.75 * pow(0.5 + 0.5 * sin(elapsed * 11.0 + aGlint.w * 40.0), 3.0);
    vGlow = vec3(0.45, 0.98, 1.0) * pulse;

    float spin = (aGlint.y - 0.5) * 0.6;
    float c = cos(spin), s = sin(spin);
    vec4 view = fieldView() * vec4(center, 1.0);
    view.xy += ubo.cameraPosition.w * mat2(c, s, -s, c) * position.xy * size;
    gl_Position = ubo.projection * view;
}
