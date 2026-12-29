#version 450
#extension GL_GOOGLE_include_directive : require
#define FIELD_VERTEX
#include "field_space.glsl"
#include "field_flight.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 uv;
layout(location = 3) in vec3 aPart; // body / forewing / hindwing, side, tail length

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec3 vWorld;
layout(location = 2) out float vLit;
layout(location = 3) out float vPalette;
layout(location = 4) out float vWing;
layout(location = 5) out float vThrough;
layout(location = 6) out float vPulse;
layout(location = 12) out vec3 shadowPosition;
layout(location = 13) out vec3 shadowNormal;

void main() {
    float time = ubo.time.w;
    float phase = aHome.w * fullTurn;
    Flight flight = butterflyAt(time);
    vec3 right = cross(flight.forward, flight.up);
    float size = abs(aWay.z) * fadeNearEye(flight.center);
    vec3 local = position;
    vec3 localNormal = normal;
    vPalette = aWay.w;
    vWing = aPart.x;
    vUv = vec2(0.0);

    if (vWing > 0.5) {
        // The wing tip trails the root. Hindwings follow the forewings.
        float side = aPart.y;
        float reach = abs(position.x);
        float hind = step(1.5, vWing);
        float lag = flight.beat - reach * 0.75 - hind * 0.35 + position.y * 0.25;
        float flap = 0.34 + 0.92 * cos(lag) + 0.10 * cos(2.0 * lag);
        float glide = 0.30 + 0.05 * sin(time * 4.0 + phase) + 0.10 * reach;
        float rest = 0.86 + 0.42 * sin(time * 1.5 + phase)
                   * (0.6 + 0.4 * sin(time * 0.43 + phase * 2.0));
        float angle = mix(mix(flap, glide, flight.glide), rest, flight.perched) - hind * 0.05;

        float along = position.y;
        if (abs(vPalette - 3.0) < 0.5) {
            along -= aPart.z * 0.34;
            reach -= aPart.z * 0.05;
        }
        along += (1.0 - hind) * reach * 0.10 * sin(lag) * (1.0 - flight.glide) * (1.0 - flight.perched);
        local = vec3(side * reach * cos(angle), along, reach * sin(angle) + 0.02);
        localNormal = vec3(-side * sin(angle), 0.0, cos(angle));
        // The yellow butterfly uses a tinted copy of the white pattern.
        float column = vPalette > 3.5 ? 2.0 : floor(vPalette + 0.5);
        vUv = uv + vec2(column * 0.25, 0.0);
    } else {
        local.z += 0.05 * sin(flight.beat) * step(position.y, -0.1) * position.y
                 * (1.0 - flight.glide) * (1.0 - flight.perched);
    }

    mat3 axes = mat3(right, flight.forward, flight.up);
    vWorld = flight.center + (axes * local) * size;
    vec3 worldNormal = axes * localNormal;
    float sun = dot(worldNormal, uSun);
    if (vWing > 0.5) {
        float eye = dot(worldNormal, fieldEye() - vWorld);
        float facing = sun * sign(eye);
        vLit = 0.78 + 0.22 * clamp(facing * 1.6, -0.6, 1.0);
        vThrough = clamp(-facing, 0.0, 1.0);
    } else {
        vLit = 0.6 + 0.4 * clamp(sun, -1.0, 1.0);
        vThrough = 0.0;
    }
    vPulse = 0.75 + 0.25 * sin(time * 2.1 + phase);

    // Sample a single shadow at the body even as the wings move.
    mat4 view = fieldView();
    shadowPosition = sceneFromView((view * vec4(flight.center, 1.0)).xyz);
    shadowNormal = transpose(mat3(ubo.view)) * normalize((view * vec4(uSun, 0.0)).xyz);
    gl_Position = ubo.projection * view * vec4(vWorld, 1.0);
}
