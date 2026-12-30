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

    // Two fixed orientations of the brush alternate in patches.
    vec2 a = mat2(0.94, 0.34, -0.34, 0.94) * p;
    vec2 b = mat2(0.42, -0.91, 0.91, 0.42) * p;
    float lay = smoothstep(0.40, 0.60, noise2(p * 0.42 + 21.0));
    float dab = mix(noise2(a * vec2(0.9, 2.3)), noise2(b * vec2(0.9, 2.1) + 7.0), lay);
    float fleck = mix(noise2(a * vec2(3.0, 7.0) + 11.0), noise2(b * vec2(2.8, 6.4) + 3.0), lay);
    float wide = noise2(p * 0.55 + 4.0);
    float fine = noise2(p * 9.0 + vec2(a.x * 3.0, 0.0));
    float grain = (fine - 0.5) * detailWeight(0.10, pixel);
    float edge = cover.x + (wide - 0.5) * 0.20 + (dab - 0.5) * 0.26 + (fleck - 0.5) * 0.20 * near;
    float islet = noise2(p * 1.9 + vec2(61.0, 17.0)) + (fleck - 0.5) * 0.22;
    float border = edge + grain * 0.10 - 0.24 * smoothstep(0.66, 0.80, islet) * (1.0 - smoothstep(0.62, 0.86, edge));
    float soil = smoothstep(0.500, 0.545, border);

    vec3 turf = vec3(0.0), earth = vec3(0.0);
    if (soil < 1.0) {
        turf = greenAt(p, cover.y + (dab - 0.5) * 0.30 * near + (wide - 0.5) * 0.22);
        turf *= 0.90 + 0.20 * fleck * near;
        turf = turfPaint(turf, p, smoothstep(0.44, 0.505, border) * (1.0 - soil), fleck, grain, near);
    }
    if (soil > 0.0) {
        earth = mix(vec3(0.7011, 0.5457, 0.2462), vec3(0.8388, 0.7011, 0.3613),
                    smoothstep(0.22, 0.68, (wide + dab) * 0.5));
        earth = mix(earth, vec3(0.8963, 0.7991, 0.4910), smoothstep(0.60, 0.85, fleck) * 0.40 * near);
        earth *= 1.0 - 0.13 * smoothstep(0.64, 0.80, noise2(b * vec2(1.6, 2.6) + 40.0)) * near;
        earth = mix(earth, vec3(0.42, 0.48, 0.13), (1.0 - smoothstep(0.58, 0.71, edge)) * 0.30);
        earth = sandPaint(earth, p, p.x - pathX(p.y), edge, border, fleck, grain, near, pixel);
    }
    vec3 paint = petals(mix(turf, earth, soil), p, edge, near * detailWeight(0.05, pixel));
    paint = stoneSlabs(paint, p, b, cover.x, dab, fleck, fine, near);
    vec3 up = normalize(normal);
    float light = sunVisibility(scenePos, sunReceiverNormal(scenePos))
                * smoothstep(0.05, 0.62, dot(up, uSun));
    vec3 c = sunlit(paint, light) + paint * meadowLamp(scenePos, up);
    outColor = vec4(inHaze(c, world), 1.0);
}
