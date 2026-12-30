#version 450
#extension GL_GOOGLE_include_directive : require
#include "meadow_air.glsl"
#include "sun_shadow.glsl"
#include "scene_fog.glsl"

layout(location = 0) out vec4 outColor;
layout(location = 0) in vec3 world;
layout(location = 1) in vec3 surface;
layout(location = 2) in vec4 bark;
layout(location = 3) in vec2 kindHeight;
layout(location = 4) in vec3 lamp;

void main() {
    vec3 scenePos = (ubo.model * vec4(world,1.0)).xyz;
    float visibility = sunVisibility(scenePos, normalize(surface));
    float near = 1.0 - smoothstep(12.0, 40.0, distance(daylightWorldPosition(ubo.cameraPosition.xyz), world));
    // Long strokes run up the wood, twisting a little. The pattern is read across the grain, so it closes round the trunk.
    vec2 q = bark.xy + vec2(bark.z * 0.17, bark.z * -0.21) + 20.0; float high = kindHeight.y;
    float broken = smoothstep(0.30, 0.70, noise2(vec2(bark.z * 1.1, (q.x + q.y) * 0.9)));
    float ridge = mix(noise2(q * 1.25), noise2(q * 1.55 + 7.0), broken), fine = mix(noise2(q * 4.2 - bark.z * 0.7), noise2(q * 4.8 + 3.0 + bark.z * 0.5), broken);
    vec3 up = normalize(surface);
    float grey = step(0.5, kindHeight.x) * step(kindHeight.x, 1.5), pine = step(1.5, kindHeight.x) * step(kindHeight.x, 2.5), birch = step(2.5, kindHeight.x);
    vec3 dark = vec3(0.1559, 0.1022, 0.0648) + grey * vec3(0.040, 0.058, 0.060) + pine * vec3(0.010, -0.026, -0.022) + birch * vec3(0.385, 0.405, 0.375);
    vec3 pale = vec3(0.3419, 0.2384, 0.1470) + grey * vec3(0.070, 0.110, 0.125) + pine * vec3(0.060, -0.045, -0.040) + birch * vec3(0.450, 0.520, 0.530);
    vec3 c = mix(dark, pale, smoothstep(0.22, 0.78, ridge + (fine - 0.5) * 0.34 * near));
    c = mix(c, vec3(0.070, 0.050, 0.044), descending(0.36, 0.20, ridge) * 0.55 * near * (1.0 - birch));
    // Birch peels in short dark dashes that lie across the trunk.
    float dash = noise2(vec2((q.x - q.y) * 1.05, bark.z * 9.0)) * 0.74 + noise2(vec2((q.x + q.y) * 0.80, bark.z * 1.7 + 9.0)) * 0.40;
    c = mix(c, vec3(0.075, 0.062, 0.058), birch * smoothstep(0.70, 0.78, dash) * mix(0.55, 0.92, near));
    // Moss climbs a little way up from the roots, and lies along the tops of the limbs.
    float moss = descending(0.62, 0.05, high + (ridge - 0.5) * 1.1) * 0.75 + smoothstep(0.45, 0.95, up.y) * 0.35 * step(1.0, high);
    c = mix(c, vec3(0.150, 0.260, 0.045), clamp(moss, 0.0, 0.8) * (1.0 - birch * 0.6) * (0.55 + 0.45 * fine));
    // Where a limb goes in among the leaves it takes their colour, so it melts into them.
    c = mix(vec3(0.030, 0.120, 0.055), c, smoothstep(0.0, 0.55, bark.w));
    float light = visibility * smoothstep(-0.08, 0.70, dot(up, uSun) + (ridge - 0.5) * 0.30 * near) * (0.35 + 0.65 * bark.w);
    // Shade is not flat: the sky lights it from above and the grass from below.
    float round1 = 0.80 + 0.34 * smoothstep(-0.7, 0.7, up.x * -0.5 + up.y * 0.6 + up.z * 0.3) + (ridge - 0.5) * 0.35;
    c = sunlit(c, light) * mix(mix(vec3(2.05, 1.20, 0.84), vec3(1.55, 1.10, 0.92), birch) * round1, vec3(1.0), light) + c * lamp * 1.3;
    c += vec3(0.020, 0.034, 0.006) * descending(1.8, 0.0, high) * (1.0 - light);
    // A tiled forest uses the same air as the hills behind it. Only the
    // original clearing has a mist rim centred on the world origin.
    vec3 haze = ubo.terrainStyle.x > 0.5 ? inHaze(c, world)
        : applySceneFog(c, sceneFogAt((ubo.model * vec4(world, 1.0)).xyz, true));
    outColor = vec4(haze, 1.0);
}
