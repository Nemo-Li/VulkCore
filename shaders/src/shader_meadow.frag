#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_fog.glsl"
#include "sky_clouds.glsl"
#include "sun_shadow.glsl"

layout(location = 0) in vec2 leafUv;
layout(location = 1) in vec3 surface;
layout(location = 2) in vec4 paint; // rock -1, opaque 0, leaf card 1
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
    vec3 ray = scenePos - ubo.cameraPosition.xyz;
    float metres = length(ray) / max(ubo.cameraPosition.w, 1e-7);
    vec2 pigment = leaf.rg / leaf.a - 0.5;
    float broad = smoothstep(-0.36, 0.94, facing + 0.10 * n.y) * mix(0.27, 1.0, vis);
    // Read the folded leaves most clearly on sunlit lobes. Suppress their
    // contrast in shadow and at distance without flattening the crown itself.
    float detail = (1.0 - 0.70 * smoothstep(13.0, 60.0, metres))
                 * mix(0.36, 1.0, smoothstep(0.08, 0.73, broad));
    float light = clamp(broad + pigment.r * detail * 0.91, 0.0, 1.0);
    float gold = smoothstep(0.96, 1.45, paint.r / max(paint.g, 0.001));
    vec3 shadow = mix(vec3(0.29,0.36,0.78), vec3(0.62,0.44,0.67), gold);
    vec3 sky = mix(vec3(0.062,0.035,0.049), vec3(0.034,0.038,0.025), gold);
    vec3 fill = ambient * (paint.rgb * shadow + sky) * (0.84 + 0.16 * smoothstep(-0.56,0.38,n.y));
    vec3 base = vec3(0.42,0.41,0.37) * light;
    float crest = smoothstep(0.42, 1.0, light) * (1.0 + pigment.g * detail * 0.54);
    vec3 tips = mix(vec3(0.39,0.14,0.035), vec3(0.035,0.13,0.02), gold) * crest;
    vec3 lit = fill + paint.rgb * sun * (base + tips);
    // A little upwelling light from the pasture reveals the underside.
    lit += (1.0 - light) * (1.0 - smoothstep(-0.68, 0.51, n.y)) * ambient * vec3(0.026,0.018,0.007);

    // Backlight shines through the crown rim only when looking toward the sun.
    vec3 view = normalize(ray);
    float rim = 1.0 - abs(dot(n, view));
    float transmission = pow(max(0.0, dot(view, normalize(ubo.sunLightDirection.xyz))), 3.0);
    lit += paint.rgb * sun * vec3(0.61,0.46,0.20) * transmission * rim * rim * vis;
    return lit * (1.0 + 0.47 * detail * pigment.r);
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
        leaf = textureGrad(spray, leafUv, 0.63 * dx, 0.63 * dy);
        if (leaf.a < 0.42) discard;
    }
    // Lift the receiver slightly on bevels where a shadow texel spans several
    // rock facets. The offset is in metres, before scene normalisation.
    vec3 receiver = scenePos;
    if (paint.a < 0.0) {
        receiver += n * (0.032 * ubo.cameraPosition.w);
        geometric = n;
    } else if (paint.a > 0.0) {
        // localPoint stores the undeformed card centre in scene space.
        // Bias along the light to avoid self-shadow from the facing quad.
        geometric = normalize(ubo.sunLightDirection.xyz);
        receiver = mix(localPoint, scenePos, 0.14) + geometric * (0.55 * ubo.cameraPosition.w);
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
        // Vertical grain and broken skylight on the supporting limbs. Keep
        // short stems, petals and butterfly wings out of the bark treatment.
        float trunk = smoothstep(0.68, 1.25, localPoint.y);
        float bark = mistNoise(localPoint.xz * 14.0 + vec2(0.0, localPoint.y * 0.56));
        float groove = mistNoise(localPoint.xz * 42.0 + vec2(localPoint.y * 2.1, bark));
        float grain = 0.78 + 0.30 * bark + 0.15 * groove - 0.17 * smoothstep(0.68, 0.78, groove);
        float ramp = smoothstep(-0.18, 0.76, facing + trunk * (bark - 0.5) * 0.24);
        vec3 fill = ambient * mix(vec3(0.60,0.64,0.82), vec3(0.50,0.73,0.70), trunk);
        float wrap = 0.086 * ramp * (1.0 - vis) * smoothstep(0.5, 0.86, bark);
        lit = paint.rgb * mix(1.0, grain, trunk) * (fill + sun * (ramp * 0.53 * vis + wrap));
    }
    outColor = vec4(applySceneFog(lit, sceneFogAt(scenePos)), 1.0);
}
