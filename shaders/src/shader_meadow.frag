#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_fog.glsl"
#include "sky_clouds.glsl"
#include "sun_shadow.glsl"

layout(location = 5) in vec2 leafUv;
layout(location = 1) in vec3 surface;
layout(location = 2) in vec4 paint; // rock -1, opaque 0, crown core 0.6, leaf card 1
layout(location = 3) in vec3 scenePos;
layout(location = 4) in vec3 localPoint;
layout(set = 0, binding = 1) uniform sampler2D spray;
layout(location = 0) out vec4 outColor;

// Project in two directions so a steep face never stretches into long streaks.
float brush(vec3 p) {
    return (mistNoise(p.xz + p.y * vec2(0.51,-0.23)) +
            mistNoise(p.xy * vec2(-0.87,1.33) + p.z * 0.68)) * 0.5;
}

vec3 foliage(vec3 n, float facing, float vis, vec4 leaf, vec3 ambient, vec3 sun) {
    float broad = brush(localPoint * 2.5);
    float mark = leaf.r / max(leaf.a, 0.1) - 0.67;
    // Shape the light across whole lobes first. Small leaf marks break the
    // edges of the light bands without shading the cards as individual planes.
    float tone = facing * 0.63 + n.y * 0.37 + (broad - 0.5) * 0.41 + mark * 0.54;
    float bounce = smoothstep(-0.88, 0.42, tone);
    float light = smoothstep(-0.19, 0.32, tone) * mix(0.57, 1.0, vis);
    float crest = smoothstep(0.44, 0.94, tone) * mix(0.32, 1.0, vis);
    float gold = smoothstep(1.1, 1.4, paint.r / max(paint.g, 0.001));
    vec3 shade = ambient * mix(vec3(0.34,0.47,0.65), vec3(0.56,0.41,0.62), gold) * (0.72 + 0.88 * bounce);
    vec3 cool = vec3(0.012, 0.027, 0.065) * (1.0 - light) * (1.0 - gold * 0.55);
    vec3 lit = paint.rgb * (shade + sun * (vec3(0.28, 0.24, 0.17) * light
                      + vec3(0.27, 0.18, 0.06) * crest));
    // Warm transmission at the thin outer tips, fading into the cool interior.
    float rim = 1.0 - abs(dot(n, normalize(ubo.cameraPosition.xyz - scenePos)));
    lit += sun * paint.rgb * vec3(0.25, 0.19, 0.05) * rim * rim * vis * smoothstep(-0.23,0.54,n.y);
    return (lit + cool) * (1.0 + 0.95 * mark + 0.25 * (broad - 0.5));
}

vec3 rock(vec3 n, float facing, float vis, vec3 ambient, vec3 sun) {
    vec3 p = localPoint;
    float grain = brush(p * 6.4);
    float grit = brush(p * 36.0);
    float strata = p.y + p.x * 0.11 - p.z * 0.085 + grain * 0.093 + grit * 0.024;
    float veins = mistNoise(vec2(p.x * 3.3 + p.z * 3.9, strata * 18.0));
    float cleft = 1.0 - smoothstep(0.14, 0.31, veins);
    float chips = smoothstep(0.62, 0.76, veins);
    float lichen = n.y + 0.68 * (grain - 0.5) + 0.48 * (grit - 0.5) + 0.12 * (veins - 0.5);
    float moss = smoothstep(0.87, 0.99, lichen) * smoothstep(0.06, 0.51, p.y);
    vec3 stone = paint.rgb * (0.52 + 0.51 * grain + 0.34 * grit + 0.34 * chips - 0.48 * cleft);
    vec3 turf = mix(vec3(0.082,0.18,0.036), vec3(0.27,0.41,0.075), smoothstep(0.35,0.79,grain));
    vec3 pigment = mix(stone, turf * (0.51 + 0.77 * grit + 0.20 * veins), moss);
    float light = smoothstep(-0.08,0.42,facing + (veins - 0.5) * 0.43 + (grit - 0.5) * 0.21);
    vec3 shadow = vec3(0.38, 0.53, 0.78) * ambient;
    // Soften the shadow terminator on facets almost parallel to the light.
    float direct = mix(0.3, vis, smoothstep(0.0,0.31,facing));
    return pigment * (shadow + sun * direct * (0.36 * light + 0.20 * max(facing, 0.0)));
}

void main() {
    vec3 n = normalize(surface);
    vec3 geometric = sunReceiverNormal(scenePos);
    vec4 leaf = vec4(0.0);
    vec2 dx = dFdx(leafUv), dy = dFdy(leafUv);
    if (paint.a > 0.0) {
        leaf = textureGrad(spray, leafUv, 0.78 * dx, 0.78 * dy);
        if (paint.a > 0.8) {
            if (leaf.a < 0.38) discard;
        } else {
            // Stagger two layers of leaves over a darker base inside the canopy.
            vec4 back = textureGrad(spray, leafUv + 0.5, dx, dy);
            leaf.r += (1.0 - leaf.a) * (back.r + (1.0 - back.a) * 0.56);
            leaf.a = 1.0;
        }
    }
    // Lift the receiver slightly on bevels where a shadow texel spans several
    // rock facets. The offset is in metres, before scene normalisation.
    vec3 receiver = scenePos;
    if (paint.a < 0.0) {
        receiver += n * (0.032 * ubo.cameraPosition.w);
        geometric = n;
    } else if (paint.a > 0.0) {
        // Sample just above the canopy to avoid a dark square from the spray itself.
        receiver += normalize(ubo.sunLightDirection.xyz) * (0.14 * ubo.cameraPosition.w);
        geometric = n;
    }
    float vis = sunVisibility(receiver, geometric) * skyCloudSunTransmission(scenePos);
    float facing = dot(n, normalize(ubo.sunLightDirection.xyz));
    vec3 ambient = ubo.ambientLight.rgb * ubo.ambientLight.w;
    vec3 sun = ubo.sunLightColor.rgb * ubo.sunLightDirection.w;
    vec3 lit;
    if (paint.a > 0.0) {
        lit = foliage(n, facing, vis, leaf, ambient, sun);
    } else if (paint.a < 0.0) {
        lit = rock(n, facing, vis, ambient, sun);
    } else {
        float bark = mistNoise(localPoint.xz * 11.0 + vec2(0.0, localPoint.y * 0.56));
        float ramp = smoothstep(-0.16, 0.76, facing);
        lit = paint.rgb * (0.83 + 0.31 * bark) *
            (ambient * vec3(0.60,0.64,0.82) + sun * ramp * 0.61 * vis);
    }
    outColor = vec4(applySceneFog(lit, sceneFogAt(scenePos)), 1.0);
}
