// Anime-meadow's turf and weathered stone applied to arbitrary tiled terrain.
// The map controls coverage, roads, snow and bare rock. Brush coordinates stay
// in terrain metres so camera movement and LOD changes never slide the paint.
#include "terrain_pasture.glsl"
#include "meadow_soil.glsl"
layout(set = 0, binding = 4) uniform sampler2D strokes;
layout(set = 0, binding = 8) uniform sampler2D rockFace;
#include "meadow_rock.glsl"

vec3 meadowTurf(vec2 p, vec3 tint, float verge, float d, float pixel) {
    float near = descending(63.0, 25.0, d);
    float dab = fieldNoise(p * vec2(0.85, 1.90));
    float fleck = fieldNoise(p * vec2(3.0, 6.5) + 7.0);
    float grain = (fieldNoise(p * 9.0) - 0.5) * detailWeight(0.10, pixel);
    float tone = pastureTone(p, tint) + (dab - 0.5) * 0.28 * near;
    vec3 turf = pastureColor(p, tone, verge);
    turf = turfPaint(turf, p, verge, fleck, grain, near);
    turf *= 0.9 + (fleck - 0.5) * 0.22 * near;
    // Match the part of the lit grass tips that disappears with the last tufts.
    float wave = windGust(p);
    float handoff = smoothstep(32.0, 90.0, d);
    turf = mix(turf, bladeTip(tone, 0.48, wave, 0.5), 0.22 * handoff);
    turf *= 1.0 + (wave - 0.5) * 0.12 * descending(210.0, 60.0, d);
    return petals(turf, p, verge, near * detailWeight(0.05, pixel));
}

// Keep long strokes vertical even on curved heightfields. Blending the two
// axis projections avoids a discontinuous tangent or a rotating UV origin.
float bluffStroke(vec3 p, vec3 n, vec2 frequency) {
    float a = fieldNoise(p.xy * frequency);
    float b = fieldNoise(p.zy * frequency + 19.0);
    return mix(a, b, n.x * n.x / max(0.001, dot(n.xz, n.xz)));
}

// The painted path uses the road-layer slots for cliff, grassy cliff and moss.
// Keep the full albedo patterns in terrain space after the 4 m detail tiles
// have faded to their average colours. Missing archive layers retain the paint.
vec3 meadowRockAlbedo(StoneProjection plane, float growth, vec3 paint) {
    ivec3 layers = ivec3(material.waterSurface.yzw);
    const float cliffSize = 144.0;
    TerrainProjection cliff = TerrainProjection(plane.world / cliffSize, plane.dx / cliffSize,
        plane.dy / cliffSize, plane.weights);
    float cover = layers.y >= 0 ? smoothstep(0.40, 0.80, growth) : 0.0;
    float moss = smoothstep(0.68, 1.02, growth);
    vec3 stone = paint;
    if (layers.x >= 0 && cover < 1.0) {
        stone = sampleAlbedo(uint(layers.x), cliff, false) * 4.1;
    }
    if (cover > 0.0) {
        vec3 ledge = sampleAlbedo(uint(layers.y), cliff, false) * vec3(3.1, 3.8, 2.5);
        stone = mix(stone, ledge, cover);
    }
    if (layers.z >= 0 && moss > 0.0) {
        const float mossSize = 54.0;
        TerrainProjection ridge = TerrainProjection(plane.world / mossSize, plane.dx / mossSize,
            plane.dy / mossSize, plane.weights);
        vec3 mossColor = sampleAlbedo(uint(layers.z), ridge, false) * vec3(4.5, 5.4, 2.8);
        stone = mix(stone, mossColor, 0.78 * moss);
    }
    return stone;
}

vec3 meadowCliff(vec3 p, vec3 face, vec3 dx, vec3 dy, vec3 source, vec4 regional,
                 float d, float visibility, float grass, float exposure) {
    bool textured = textureSize(strokes, 0).x > 1 && textureSize(rockFace, 0).x > 1;
    float detail = textured ? descending(83.0, 24.0, d) : 0.0;
    float stroke = bluffStroke(p, face, vec2(0.085, 0.007));
    float dry = bluffStroke(p, face, vec2(0.29, 0.024));
    float warmth = smoothstep(0.25, 0.78, 0.60 * stroke + 0.40 * dry);
    vec3 stone = mix(vec3(0.19, 0.27, 0.36), vec3(0.64, 0.67, 0.61), warmth);
    stone = mix(stone, source * 1.7, 0.23);
    // Retain broad facets as the fine stone pattern recedes. Warp the
    // sampling origin by the long brush marks to hide repeats on large walls.
    vec3 n = face;
    float scale = descending(330.0, 95.0, d);
    vec3 warp = vec3(stroke, 0.42 * dry, stroke - dry) * 2.4;
    StoneProjection plane = StoneProjection(p + warp, dx, dy, rockProjectionWeights(face, 1.0));
    if (detail < 1.0 && regional.a < 1.0) {
        float growth = face.y + (dry - 0.5) * 0.28 + grass * 0.12 - exposure * 0.59;
        stone = mix(stone, meadowRockAlbedo(plane, growth, stone), 0.90);
    }
    stone = stone * (1.0 - regional.a) + regional.rgb;
    if (scale > 0.0 && textured) {
        vec4 ridge = relief(plane, 0.052, vec2(0.42), vec2(0.11), vec2(0.83));
        n -= ridge.xyz * (1.45 * scale);
        stone *= 1.0 + scale * clamp(ridge.w, -0.25, 0.28) * 0.72;
    }
    if (detail > 0.0) {
        vec2 brush = brushStrokes(plane) - 0.5;
        vec4 facet = relief(plane, 0.38462, vec2(0), vec2(0), vec2(0.37, 0.21));
        float micro = descending(30.0, 10.0, d);
        if (micro > 0.0) facet.xyz += relief(plane, 1.41, vec2(0.31), vec2(0.57), vec2(0.13)).xyz * (0.30 * micro);
        n -= facet.xyz * (2.20 * detail);
        float patchTone = fieldNoise(p.xz * 0.8 + p.y * 0.6) - 0.5;
        float wear = max(0.0, facet.w * 2.2);
        float crack = clamp(-facet.w * 2.1, 0.0, 1.0);
        float level = smoothstep(0.35, 0.85, face.y);
        float sand = clamp(warmth + brush.x * 0.9 + patchTone * 0.5, 0.0, 1.0);
        vec3 color = mix(vec3(0.3278, 0.3467, 0.3467), vec3(0.6105, 0.5457, 0.4179), sand);
        float layer = p.y * 2.7 + patchTone * 0.65 + brush.y * 0.12 + brush.x * 0.10 + dry * 1.8;
        color *= rockStrata(p, layer, (1.0 - level) * (0.35 + 0.65 * micro));
        color *= (1.0 + dot(brush, vec2(0.34, 0.26))) * (1.0 - crack * 0.55);
        color = mix(color, vec3(0.86, 0.785, 0.61), clamp(wear * 0.45, 0.0, 1.0));
        float growth = mix(normalize(n).y, face.y, 0.5) + patchTone * 0.27 + brush.x * 0.25 + grass * 0.16;
        float moss = smoothstep(0.89, 0.98, growth) * mix(0.55, 1.0, grass);
        float damp = smoothstep(0.78, 0.89, growth) * (1.0 - moss);
        color *= mix(vec3(1.0), vec3(0.62, 0.68, 0.55), damp);
        color = mix(color, mix(vec3(0.07, 0.216, 0.033), vec3(0.31, 0.52, 0.09), sand), moss);
        // Preserve mapped stone and snow under the close-up facet shading.
        color = color * (1.0 - regional.a) + regional.rgb * (1.0 - crack * 0.42 + wear * 0.16);
        stone = mix(stone, color, detail);
    }
    // Mapped stone already receives cool sky fill and atmospheric scattering.
    float cool = smoothstep(37.0, 175.0, d) * (1.0 - regional.a);
    stone *= mix(vec3(1.0), vec3(0.74, 0.87, 1.04), cool);
    float facing = dot(normalize(n), uSun) + (stroke - 0.5) * 0.45 + (dry - 0.5) * 0.22;
    float light = smoothstep(-0.05, 0.42, facing) * visibility;
    float warmRock = smoothstep(0.0, 0.15, regional.r - regional.b);
    stone *= mix(vec3(1.0), vec3(1.65, 1.05, 0.82), warmRock * (1.0 - light));
    float sky = 0.96 + 0.24 * dot(face, vec3(0.535, 0.0, 0.845)) + 0.12 * face.y;
    return pastureLight(stone, light) * mix(sky * vec3(1.36, 1.27, 1.15), vec3(1.0), light);
}

vec3 paintedLand(vec3 p, vec3 n, vec3 dx, vec3 dy, float d, vec3 albedo, float rock,
                 vec4 grass, float roadClear, vec4 trail, float visibility, vec3 lamp) {
    float facing = dot(n, uSun);
    float light = smoothstep(0.03, 0.61, facing) * visibility;
    // Preserve native colours on snow, beaches and other uncovered biomes.
    float snow = smoothstep(0.32, 0.61, min(albedo.b, albedo.g));
    float steep = descending(0.78, 0.35, n.y);
    float cliff = smoothstep(0.14, 0.79, max(rock, steep));
    vec4 regional = vec4(0.0);
    if (cliff > 0.0 && textureSize(materialMaps, 0).x > 2) {
        // Keep the map's pair of textures and weight even beyond the detail
        // cutoff. A large projection lets the rock faces survive minification.
        const float size = 112.0;
        TerrainProjection wall = TerrainProjection(p / size, dx / size, dy / size, rockProjectionWeights(n, 1.0));
        regional = sampleDetail(wall, true);
    }
    cliff *= 1.0 - snow * (1.0 - regional.a);
    vec3 ground = pastureLight(albedo * mix(1.75, 1.16, snow), light);
    vec4 turfCover = grass * (1.0 - cliff);
    float edge = 0.0;
    if (cliff > 0.0) {
        float ridge = smoothstep(0.56, 0.86, n.y) * smoothstep(45.0, 95.0, d) * descending(1050.0, 600.0, d);
        float exposure = 0.0;
        if (ridge > 0.0 && regional.a < 1.0 && material.waterSurface.w >= 0.0) {
            // Break the moss into shelves and smaller gaps anchored to the hillside.
            float moisture = 0.63 * fieldNoise(p.xz * 0.074 + p.y * 0.018)
                           + 0.37 * fieldNoise(p.xz * 0.23 + 8.3);
            exposure = ridge * descending(0.54, 0.25, moisture);
            if (material.waterSurface.x > 0.0) {
                // The coarser cover mip carries the neighbouring meadow's tint
                // into the damp margins, even where the local grass map ends.
                vec4 nearby = textureLod(grassGroundCover, fragMacroUv, 3.0);
                edge = ridge * cliff * (1.0 - regional.a) * smoothstep(0.34, 0.72, moisture);
                turfCover += edge * 0.75 * mix(nearby, grass, grass.a);
            }
        }
        vec3 stone = meadowCliff(p, n, dx, dy, albedo, regional, d, visibility, grass.a, exposure);
        ground = mix(ground, stone, cliff);
    }
    // Match Meadow::trailEdge: the red cover channel changes by one over
    // three metres. Keep the centre solid even on narrow footpaths.
    float trailMix = trail.w * (1.0 - smoothstep(0.35, 1.35, trail.y));
    float lawn = turfCover.a * roadClear;
    if (lawn > 0.001 && trailMix < 1.0) {
        float pixel = max(length(dx.xz), length(dy.xz)) * 0.5;
        vec3 turf = meadowTurf(p.xz, turfCover.rgb / turfCover.a, 0.0, d, pixel);
        // The distant meadow breaks into broad sunlit slopes and darker woods.
        float woods = 0.55 * fieldNoise(p.xz * 0.022 + p.y * 0.03)
                    + 0.30 * fieldNoise(p.xz * 0.089 + 5.0)
                    + 0.15 * fieldNoise(p.xz * 0.38 + 17.0);
        float trees = smoothstep(0.51, 0.60, woods) * smoothstep(95.0, 340.0, d);
        turf = mix(turf, vec3(0.091, 0.31, 0.091), trees * 0.78);
        ground = mix(ground, pastureLight(turf, light), lawn);
        ground *= 1.0 - 0.38 * (cliff - edge) * lawn;
    }
    ground += lamp * mix(albedo, vec3(0.28, 0.53, 0.08), lawn);
    if (trailMix > 0.0) {
        float cover = clamp(0.5 - trail.y / min(3.0, 2.0 * trail.z), 0.0, 1.0);
        float tone = pastureTone(p.xz, grass.rgb / max(0.001, grass.a));
        vec3 paint = meadowGroundPaint(p.xz, vec2(cover, tone), trail.x * trail.z,
            descending(60.0, 25.0, d), 0.5 * max(length(dx.xz), length(dy.xz)));
        ground = mix(ground, pastureLight(paint, light) + lamp * paint, trailMix);
    }
    return ground;
}
