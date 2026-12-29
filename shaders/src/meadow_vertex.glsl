#include "scene_frame.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 motion;
layout(location = 3) in vec4 color;
layout(location = 6) in vec4 mapping;
#ifdef MEADOW_INSTANCED
layout(location = 7) in mat4 instanceTransform;
#else
layout(push_constant) uniform Object { mat4 transform; } object;
#endif
// UV and colour locations are shared with sun_caster_mesh.frag.
layout(location = 0) out vec2 leafUv;
layout(location = 3) out vec3 scenePos;
layout(location = 4) out vec3 localPoint;
layout(location = 1) out vec3 surface;
layout(location = 2) out vec4 paint;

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
    // Roll the whole twig in a breeze, preserving its shape at grazing angles.
    float roll = 0.085 * sin(ubo.time.w * 2.4 + 270.0 * motion.y);
    float c = cos(roll), s = sin(roll);
    corner = mat2(c, s, -s, c) * corner;
    float along = dot(corner, axis.xy);
    vec3 offset = vec3(corner - axis.xy * (along / (1.0 + axis.z)), -along);
    return transpose(view) * offset;
}

void main() {
#ifdef MEADOW_INSTANCED
    mat4 transform = instanceTransform;
#else
    mat4 transform = object.transform;
#endif
    vec3 p = (transform * vec4(position, 1.0)).xyz;
    float t = ubo.time.w;
    if (motion.x < -1.5) {
        vec3 root = transform[3].xyz;
        float phase = dot(root.xz, vec2(1.71, 2.03));
        float angle = 0.245 * t - 1.0 + 0.21 * sin(phase);
        vec3 circle = vec3(15.0 * sin(angle), 21.0 + 1.6 * sin(phase + angle), -10.0 * cos(angle));
        vec3 forward = normalize(vec3(15.0 * cos(angle), 1.6 * cos(phase + angle), 10.0 * sin(angle)));
        vec3 right = normalize(cross(vec3(0,1,0), forward));
        vec3 top = cross(forward, right);
        float beat = t * 18.0 + phase;
        float stroke = smoothstep(0.12, 0.78, sin(t * 1.7 + phase));
        float elbow = 0.18 + 0.74 * stroke * sin(beat);
        float tip = -0.12 + 0.94 * stroke * sin(beat - 0.85);
        float span = abs(position.x);
        vec2 wing = min(span,0.33) * vec2(cos(elbow),sin(elbow))
                  + max(0.0,span-0.33) * vec2(cos(tip),sin(tip));
        float bank = 0.24 + 0.08 * sin(phase + angle);
        vec2 q = mat2(cos(bank),sin(bank),-sin(bank),cos(bank)) * vec2(sign(position.x) * wing.x, position.y + wing.y);
        p = root + length(transform[0].xyz) * (circle + right * q.x + top * q.y + forward * position.z);
    } else if (motion.x < 0.0) {
        vec3 root = transform[3].xyz;
        float phase = dot(root.xz, vec2(1.62, 3.14));
        float flap = 0.3 + 0.91 * sin(36.0 * t + phase);
        vec3 wing = vec3(position.x * cos(flap), abs(position.x) * sin(flap), position.z);
        p = (transform * vec4(wing, 1)).xyz;
        p += vec3(1.18 * sin(t * 1.3 + phase), 1.14 + 0.35 * sin(t * 2.31 + phase),
                  0.85 * cos(t * 1.7 + phase));
    } else {
        float gust = sin(dot(p.xz, vec2(0.54, 0.28)) - t * 1.75);
        // All four corners follow the same gust so the mask never shears.
        p.xz += vec2(0.86, 0.34) * (motion.x * gust + motion.y * sin(4.8 * t + p.x * 3.1 + p.y * 2.7));
    }
    scenePos = (ubo.model * vec4(p, 1.0)).xyz;
    surface = normalize(transpose(inverse(mat3(transform))) * normal);
    localPoint = position;
    if (color.a > 0.8) {
        // The whole cluster samples one part of the shadow map. The offset
        // still curves its normal, so the leaf tips pick up different light.
        localPoint = scenePos;
        vec3 offset = leafOffset(scenePos, surface);
        float size = length(transform[0].xyz) * ubo.cameraPosition.w;
        if (ubo.projection[3][3] == 0.0) {
            float distanceToEye = length(ubo.cameraPosition.xyz - scenePos);
            size *= smoothstep(0.28, 1.12, distanceToEye / max(size, 1e-7));
        }
        scenePos += offset * size;
        // Curvature is independent of the enlarged areas at lower LODs.
        surface = normalize(surface + normalize(offset) * 0.34);
    }
    paint = color;
    leafUv = mapping.xy;
    gl_Position = ubo.projection * ubo.view * vec4(scenePos, 1.0);
}
