#version 450
#extension GL_GOOGLE_include_directive : require
#include "meadow_air.glsl"
#include "sun_shadow.glsl"
#include "scene_fog.glsl"

layout(location = 0) out vec4 outColor;
layout(location = 0) in vec2 leafUv;
layout(location = 1) in vec3 world;
layout(location = 2) in vec3 paint;
layout(location = 3) in vec3 shadowAnchor;
layout(location = 4) in vec3 lightInfo;
layout(location = 5) in vec3 lamp;
layout(set = 0, binding = 1) uniform sampler2D leaves;

void main() {
    vec4 t = texture(leaves, leafUv);
    // Single-sample target. Use the midpoint of the reference coverage ramp.
    if (t.a < 0.45) discard;
    vec3 anchor = (ubo.model * vec4(shadowAnchor,1.0)).xyz;
    float shadow = sunVisibility(anchor, uSun);
    float lit = clamp(lightInfo.x, 0.0, 1.0) * shadow;
    // Single leaves stand out where the sun strikes and melt together in the shade.
    float leaf = (t.r - 0.5) * mix(0.35, 1.5, smoothstep(0.10, 0.75, lit)) * (1.0 - lightInfo.z * 0.6);
    float light = clamp(lit + leaf * 0.62, 0.0, 1.0);
    // Golden leaves stay warm in the shade; green ones cool toward teal.
    float gold = smoothstep(0.45, 1.3, paint.r / max(paint.g, 0.001));
    vec3 c = paint * mix(mix(vec3(0.42, 0.78, 1.05), vec3(0.90, 0.74, 0.60), gold), vec3(1.0), smoothstep(0.0, 0.35, light + leaf * 0.2));
    c = mix(c, paint * mix(vec3(2.30, 1.46, 0.90), vec3(1.62, 1.75, 1.30), gold), smoothstep(0.45, 1.0, light) * (0.72 + 0.5 * (t.g - 0.5)));
    c = mix(sunlit(c, light), c * mix(vec3(0.54, 0.44, 0.30), uSunTint, light), gold);
    // Looking toward the sun, the thin rim of the crown glows.
    float glow = pow(max(0.0, dot(normalize(world - daylightWorldPosition(ubo.cameraPosition.xyz)), uSun)), 3.0);
    c += paint * vec3(1.9, 1.5, 0.5) * glow * (0.10 + 0.90 * lightInfo.y * lightInfo.y) * (0.5 + t.r) * shadow * 0.7;
    c += paint * lamp * 1.4;
    // A tiled forest uses the same air as the hills behind it. Only the
    // original clearing has a mist rim centred on the world origin.
    vec3 haze = ubo.terrainStyle.x > 0.5 ? inHaze(c, world)
        : applySceneFog(c, sceneFogAt((ubo.model * vec4(world, 1.0)).xyz, true));
    outColor = vec4(haze, 1.0);
}
