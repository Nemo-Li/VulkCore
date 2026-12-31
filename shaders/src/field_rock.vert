#version 450
#extension GL_GOOGLE_include_directive : require
#include "field_space.glsl"

layout(push_constant) uniform RockObject { mat4 transform; } rock;
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 layer; // stratum and tone
layout(location = 3) in vec3 weathering; // wear, hollows and sky exposure
layout(location = 6) in vec4 cutProfile; // elevation over ground, height, soil, interior
layout(location = 7) in mat4 instance;
layout(location = 11) in vec4 foot; // height, local ground gradient, soil

layout(location = 0) out vec3 world;
layout(location = 1) out vec3 surface;
layout(location = 2) out vec3 lamp;
layout(location = 3) out vec3 profile;
layout(location = 4) out vec4 appearance;
layout(location = 5) out float soilMask;
layout(location = 6) flat out float cutFace; // -1 intact, 0 cut exterior, 1 interior

void main() {
    appearance = vec4(weathering, layer.y);
    if (cutProfile.y > 0.0) {
        // The CPU baked the instance pose into each cut vertex. Keep the original
        // projection coordinates while the loose half moves in the scene.
        world = position;
        surface = normalize(normal);
        profile = vec3(cutProfile.x, layer.x, cutProfile.y);
        soilMask = cutProfile.z;
        cutFace = cutProfile.w;
        vec4 scene = ubo.model * rock.transform * vec4(position, 1.0);
        gl_Position = ubo.projection * ubo.view * scene;
        lamp = meadowLamp(scene.xyz, mat3(rock.transform) * surface);
        return;
    }
    cutFace = -1.0;
    vec3 root = instance[3].xyz;
    float height = foot.x;
    vec3 local = position;
    if (paintedTerrain()) {
        float end = mix(32.0, 78.0, smoothstep(0.08, 0.70, height));
        float scale = 1.0 - smoothstep(end * 0.78, end, distance(fieldEye().xz, root.xz));
        if (scale < 0.01) { gl_Position = vec4(2,2,2,1); return; }
        local *= scale;
    }
    world = (instance * vec4(local, 1.0)).xyz;
    // The instance columns are orthogonal but rocks can be stretched vertically.
    mat3 axes = mat3(instance);
    vec3 scaleSquared = vec3(dot(axes[0], axes[0]), dot(axes[1], axes[1]), dot(axes[2], axes[2]));
    surface = normalize(axes * (normal / scaleSquared));
    vec4 scene = ubo.model * vec4(world + fieldOffset(), 1.0);
    gl_Position = ubo.projection * ubo.view * scene;

    float ground = paintedTerrain() ? root.y - dot(world.xz - root.xz, foot.yz) : elevation(world.xz);
    profile = vec3(world.y - ground, layer.x, height);
    soilMask = foot.w;
    lamp = meadowLamp(scene.xyz, surface);
}
