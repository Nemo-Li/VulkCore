#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_frame.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 motion;
layout(location = 3) in vec4 color;
layout(location = 6) in vec4 mapping;
layout(push_constant) uniform Object { mat4 transform; } object;
// UV and colour locations are shared with sun_caster_mesh.frag.
layout(location = 0) out vec2 uv;
layout(location = 3) out vec3 scenePos;
layout(location = 4) out vec3 localPoint;
layout(location = 1) out vec3 surface;
layout(location = 2) out vec4 paint;

void main() {
    vec3 p = (object.transform * vec4(position, 1.0)).xyz;
    float t = ubo.time.w;
    if (motion.x < 0.0) {
        vec3 root = object.transform[3].xyz;
        float phase = dot(root.xz, vec2(1.62, 3.14));
        float flap = 0.3 + 0.91 * sin(36.0 * t + phase);
        vec3 wing = vec3(position.x * cos(flap), abs(position.x) * sin(flap), position.z);
        p = (object.transform * vec4(wing, 1)).xyz;
        p += vec3(1.18 * sin(t * 1.3 + phase), 1.14 + 0.35 * sin(t * 2.31 + phase),
                  0.85 * cos(t * 1.7 + phase));
    } else {
        float gust = sin(dot(p.xz, vec2(0.54, 0.28)) - t * 1.75);
        // The first channel anchors roots. A separate, faster flutter moves leaf tips.
        p.xz += vec2(0.86, 0.34) * (motion.x * gust + motion.y * sin(4.8 * t + p.x * 3.1 + p.y * 2.7));
    }
    scenePos = (ubo.model * vec4(p, 1.0)).xyz;
    surface = normalize(transpose(inverse(mat3(object.transform))) * normal);
    paint = color;
    uv = mapping.xy;
    localPoint = position;
    gl_Position = ubo.projection * ubo.view * vec4(scenePos, 1.0);
}
