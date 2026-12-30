#version 450
#extension GL_GOOGLE_include_directive : require
#include "sun_shadow.glsl"
#include "meadow_air.glsl"
#include "meadow_field.glsl"
#include "meadow_soil.glsl"

layout(location = 1) in vec3 normal;
layout(location = 3) in vec3 scenePos;
layout(location = 4) in vec3 world;
layout(location = 0) out vec4 outColor;

void main() {
    vec2 p = world.xz;
    vec3 cover = coverAt(p);
    float pixel = 0.5 * max(length(dFdx(p)), length(dFdy(p)));
    float near = 1.0 - smoothstep(25.0, 60.0, distance(world, daylightWorldPosition(ubo.cameraPosition.xyz)));

    vec3 paint = meadowGroundPaint(p, cover.xy, p.x - pathX(p.y), near, pixel);
    vec3 up = normalize(normal);
    float light = sunVisibility(scenePos, sunReceiverNormal(scenePos))
                * smoothstep(0.05, 0.62, dot(up, uSun));
    vec3 c = sunlit(paint, light) + paint * meadowLamp(scenePos, up);
    outColor = vec4(inHaze(c, world), 1.0);
}
