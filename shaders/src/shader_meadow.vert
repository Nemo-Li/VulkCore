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
layout(location = 0) out vec2 casterUv;
layout(location = 3) out vec3 scenePos;
layout(location = 4) out vec3 localPoint;
layout(location = 1) out vec3 surface;
layout(location = 2) out vec4 paint;
layout(location = 5) out vec2 leafUv;

// Rotate the view's XY plane onto the sight line at the spray centre.
// Using the view basis also handles vertical views and the sun's orthographic pass.
vec3 leafOffset(vec3 center, vec3 growth) {
    mat3 view = mat3(ubo.view);
    vec3 eye = vec3(0,0,1);
    if (ubo.projection[3][3] == 0.0) {
        vec3 ray = view * (ubo.cameraPosition.xyz - center);
        eye = normalize(vec3(ray.xy, max(ray.z, 1e-7)));
    }
    // A little tilt separates neighbouring sprays without letting them turn edge-on.
    vec3 axis = normalize(eye + 0.18 * (view * growth));
    vec2 corner = mapping.zw;
    float along = dot(corner, axis.xy);
    vec3 offset = vec3(corner - axis.xy * (along / (1.0 + axis.z)), -along);
    return transpose(view) * offset;
}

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
        // All four corners follow the same gust so the mask never shears.
        p.xz += vec2(0.86, 0.34) * (motion.x * gust + motion.y * sin(4.8 * t + p.x * 3.1 + p.y * 2.7));
    }
    scenePos = (ubo.model * vec4(p, 1.0)).xyz;
    surface = normalize(transpose(inverse(mat3(object.transform))) * normal);
    if (color.a > 0.8) {
        vec3 offset = leafOffset(scenePos, surface);
        scenePos += offset * length(object.transform[0].xyz) * ubo.cameraPosition.w;
        surface = normalize(surface + offset * 0.45);
    }
    paint = color;
    // Keep the core opaque in the depth pass even where its painted leaves have gaps.
    casterUv = mapping.xy;
    leafUv = color.a > 0.8 ? mapping.xy : mapping.zw;
    localPoint = position;
    gl_Position = ubo.projection * ubo.view * vec4(scenePos, 1.0);
}
