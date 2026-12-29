#version 450
#extension GL_GOOGLE_include_directive : require
#include "field_space.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 layer; // stratum and tone
layout(location = 3) in vec3 weathering; // wear, hollows and sky exposure
layout(location = 7) in mat4 instance;
layout(location = 11) in float height;

layout(location = 0) out vec3 world;
layout(location = 1) out vec3 surface;
layout(location = 2) out vec3 lamp;
layout(location = 3) out vec3 profile;
layout(location = 4) out vec4 appearance;

void main() {
    world = (instance * vec4(position, 1.0)).xyz;
    // The instance columns are orthogonal but rocks can be stretched vertically.
    mat3 axes = mat3(instance);
    vec3 scaleSquared = vec3(dot(axes[0], axes[0]), dot(axes[1], axes[1]), dot(axes[2], axes[2]));
    surface = normalize(axes * (normal / scaleSquared));
    vec4 scene = ubo.model * vec4(world + fieldOrigin, 1.0);
    gl_Position = ubo.projection * ubo.view * scene;

    profile = vec3(world.y - elevation(world.xz), layer.x, height);
    appearance = vec4(weathering, layer.y);
    lamp = meadowLamp(scene.xyz, surface);
}
