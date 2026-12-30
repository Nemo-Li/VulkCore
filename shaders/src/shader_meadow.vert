#version 450
#extension GL_GOOGLE_include_directive : require
#include "meadow_air.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 motion;
layout(location = 3) in vec4 color;
layout(location = 5) in vec4 foot; // root and bark kind
layout(push_constant) uniform Object { mat4 transform; } object;

#include "meadow_sway.glsl"

layout(location = 0) out vec3 world;
layout(location = 1) out vec3 surface;
layout(location = 2) out vec4 bark;
layout(location = 3) out vec2 kindHeight;
layout(location = 4) out vec3 lamp;

void main() {
    mat4 transform = object.transform;
    vec3 root = (transform * vec4(foot.xyz, 1.0)).xyz;
    world = (transform * vec4(position, 1.0)).xyz;
    surface = mat3(transform) * normal;
    bark = vec4(color.rgb, motion.y);
    kindHeight = vec2(foot.w, world.y - root.y);
    world.xz += leaning(root, max(0.0, kindHeight.y));
    vec4 scenePos = ubo.model * vec4(world, 1.0);
    lamp = meadowLamp(scenePos.xyz, normalize(surface));
    gl_Position = ubo.projection * ubo.view * scenePos;
}
