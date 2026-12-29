#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_fog.glsl"
#include "sky_clouds.glsl"
#include "sun_shadow.glsl"
#include "meadow_shading.glsl"

layout(location = 0) in vec2 trail; // distance outside worn ground, offset from trail centre
layout(location = 1) in vec3 normal;
layout(location = 3) in vec3 scenePos;
layout(location = 4) in vec3 world;
layout(location = 0) out vec4 outColor;

// The waterfall lies on the north bluff's front face. Project it in metres
// onto the wall so it follows its ledges, including when viewed from the side.
vec3 cascade(vec3 wall) {
    if (abs(world.x - 37.5) > 3.0 || abs(world.z + 124.5) > 5.0) return wall;
    float drop = max(0.0, 46.0 - world.y);
    float run = sqrt(drop + 0.5) * 2.3 - 2.0 * ubo.time.w;
    float width = 0.61 + 0.036 * drop;
    float u = (world.x - 37.5 + (world.z + 124.5) * 0.20) / width;
    float strands = mistNoise(vec2(u * 4.7, run));
    float foam = mistNoise(vec2(u * 1.8, run * 1.67));
    float edge = 1.0 - smoothstep(0.34, 1.05, abs(u) + (foam - 0.5) * 0.35);
    float veil = smoothstep(15.0, 26.0, world.y) * smoothstep(0.0, 1.5, drop);
    vec3 water = mix(vec3(0.35,0.65,0.83), vec3(1.06,1.14,1.20), (strands + foam) * 0.5);
    return mix(wall, water, veil * edge * (0.58 + 0.40 * strands));
}

vec3 bluffPaint(vec3 n, float facing, float vis) {
    // Broken vertical strokes on the long faces. Project in both directions
    // to keep the streaks narrow even on a return wall.
    float cut = smoothstep(0.28, 0.86, abs(n.z));
    float seam = mix(mistNoise(world.zy * vec2(0.57,0.047)),
                     mistNoise(world.xy * vec2(0.57,0.047)), cut);
    float dry = mistNoise(vec2(dot(world.xz, vec2(1.83,-1.56)), world.y * 0.12));
    float plane = smoothstep(0.24, 0.44, facing + 0.26 * (seam - 0.5) + 0.09 * (dry - 0.5));
    float split = 1.0 - smoothstep(0.18, 0.29, seam + 0.08 * dry);
    vec3 slate = mix(vec3(0.008,0.038,0.112), vec3(0.155,0.244,0.329),
                     plane * mix(0.62, 1.0, vis));
    slate *= 0.57 + 0.39 * seam + 0.30 * dry + 0.24 * smoothstep(0.62, 0.74, seam) - 0.35 * split;
    return cascade(slate);
}

// A scatter of shallow chips on the path. Work in a rotated grid, placing
// each fleck and its contact shadow in the same cell to avoid seams.
vec3 gravel(vec3 base, vec2 point, float pixel) {
    vec2 cell = mat2(0.8, 0.6, -0.6, 0.8) * point * 3.7;
    float seed = meadowHash21(cell);
    if (seed < 0.69 || pixel > 0.09) return base;
    vec2 jitter = fract(seed * vec2(246.5, 157.2)) - 0.5;
    vec2 q = fract(cell) - 0.5 - 0.48 * jitter;
    q.x += q.y * jitter.x;
    q.y *= 1.4;
    float r = 0.055 + 0.098 * fract(seed * 34.0);
    float feather = 0.013 + pixel * 1.8;
    float shadow = 1.0 - smoothstep(r, r + feather, length(q - vec2(0.05, 0.0)));
    float chip = 1.0 - smoothstep(r - feather, r + feather, length(q));
    vec3 stone = mix(vec3(0.72, 0.64, 0.47), vec3(0.37, 0.29, 0.21), smoothstep(-r, r, q.x));
    return mix(base, mix(base * (1.0 - 0.32 * shadow), stone, chip), 1.0 - smoothstep(0.015, 0.09, pixel));
}

void main() {
    vec3 n = normalize(normal);
    vec2 p = world.xz;
    float patchTone = meadowValueNoise(p * 0.24);
    float flecks = meadowValueNoise(p * 3.6);
    float pixel = max(length(dFdx(p)), length(dFdy(p)));
    float grit = mix(meadowValueNoise(p * 17.0), 0.5, smoothstep(0.018, 0.07, pixel));
    float edge = trail.x + 0.50 * (patchTone - 0.5) + 0.65 * (flecks - 0.5) + 0.28 * (grit - 0.5);
    float road = (1.0 - smoothstep(-0.18, 0.23, edge)) * (1.0 - smoothstep(47.0, 77.0, abs(p.y)));
    vec3 turf = meadowPasture(p) * (0.75 + 0.24 * flecks);
    float wear = meadowValueNoise(p * vec2(1.2, 0.64)) * 0.52 + 0.33 * patchTone + 0.15 * flecks;
    wear += 0.075 * (1.0 - smoothstep(0.08, 0.32, abs(abs(trail.y) - 0.74)));
    vec3 sand = mix(vec3(0.535, 0.33, 0.12), vec3(0.78, 0.557, 0.226), smoothstep(0.12, 0.82, wear));
    sand *= 0.88 + 0.16 * grit + 0.09 * flecks - 0.24 * smoothstep(0.75, 0.91, grit);
    if (road > 0.0) sand = gravel(sand, p, pixel);
    float vis = sunVisibility(scenePos, sunReceiverNormal(scenePos)) * skyCloudSunTransmission(scenePos);
    float facing = dot(n, normalize(ubo.sunLightDirection.xyz));
    float light = smoothstep(-0.15, 0.78, facing);
    vec3 illumination = ubo.ambientLight.rgb * ubo.ambientLight.w * vec3(0.55, 0.62, 0.83)
        + ubo.sunLightColor.rgb * ubo.sunLightDirection.w * (0.48 * light * vis);
    vec3 lit = mix(turf, sand, road) * illumination;
    lit += (1.0 - road) * (1.0 - vis) * vec3(0.018,0.020,0.030);

    // Shape the hills with broad patches of pasture and darker wooded folds.
    float radius = length(p);
    if (radius > 27.0) {
        float wash = meadowValueNoise(p * 0.078);
        float woods = smoothstep(0.39, 0.63, 0.65 * wash + 0.28 * patchTone + 0.07 * flecks);
        vec3 rolling = mix(vec3(0.29,0.48,0.096), vec3(0.068,0.245,0.094), woods) * illumination;
        float mountain = smoothstep(67.0, 107.0, radius);
        rolling *= mix(vec3(1.0), vec3(0.55,0.69,0.93), mountain);
        lit = mix(lit, rolling, smoothstep(27.0, 61.0, radius));
        if (mountain > 0.0) {
            float wall = 1.0 - smoothstep(0.57, 0.84, n.y + 0.12 * (wash - 0.5));
            if (wall > 0.0) lit = mix(lit, bluffPaint(n, facing, vis), wall * mountain);
            // White pools of air in the saddles and at the foot of each wall.
            // Anchor them in world space and let only their upper edge drift.
            float depth = distance(daylightWorldPosition(ubo.cameraPosition.xyz), world);
            float drift = mistNoise(p * 0.058 + ubo.time.w * vec2(0.015, -0.006));
            float bank = 1.0 - smoothstep(16.0, 29.0 + wall * 7.0, world.y + 6.0 * (drift - 0.5));
            float haze = bank * smoothstep(32.0, 98.0, depth) * mountain;
            lit = mix(lit, vec3(0.69,0.89,0.98), haze * (0.59 + 0.25 * wall));
        }
    }
    outColor = vec4(applySceneFog(lit, sceneFogAt(scenePos, true)), 1.0);
}
