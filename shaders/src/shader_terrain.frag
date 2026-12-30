#version 450
#extension GL_GOOGLE_include_directive : require
#define VULKCORE_PAINTED_SPECIALIZATION

#include "scene_fog.glsl"
#include "sky_clouds.glsl"
#include "effect_lighting.glsl"
#include "sun_shadow.glsl"
#include "terrain_rock.glsl"
#include "meadow_shading.glsl"
#include "terrain_road_weights.glsl"

layout(location = 0) in vec2 fragMapUv;
layout(location = 1) in vec3 fragNormal;
layout(location = 3) in vec3 fragWorldPosition;
layout(location = 4) in vec3 fragTerrainPosition;
layout(location = 5) flat in int fragMapLayer;
layout(location = 6) in vec2 fragMacroUv;
layout(location = 0) out vec4 outColor;
#ifdef VULKCORE_SNAPSHOT
layout(location = 1) out vec4 snapshotColor;
#endif

layout(set = 0, binding = 1) uniform sampler2D macroAlbedo;
layout(set = 0, binding = 3) uniform sampler2D rockCoverage;
layout(set = 0, binding = 6) uniform sampler2DArray albedoLayers;
layout(set = 0, binding = 7) uniform sampler2DArray materialMaps;
layout(set = 0, binding = 9) uniform sampler2D grassGroundCover;
layout(push_constant) uniform MaterialPushConstants {
    mat4 nodeTransform;
    vec4 baseColor;
    uint textureFlags;
    float metallic;
    float roughness;
    float opacity;
    vec4 waterFlow;
    vec4 waterSurface;
} material;

#ifdef VULKCORE_OHOS
const bool mobileTerrain = true;
#else
const bool mobileTerrain = false;
#endif

const float detailTileSize = 4.0;

struct TerrainProjection {
    vec3 uv;
    vec3 dx;
    vec3 dy;
    vec3 weights;
};

vec3 sampleAlbedo(uint layer, TerrainProjection projection, bool upright) {
    float slice = float(layer);
    vec3 color = vec3(0.0);
    if (projection.weights.x > 0.0) {
        // Keep strata horizontal on both wall projections.
        vec2 uv = upright ? projection.uv.zy : projection.uv.yz;
        vec2 dx = upright ? projection.dx.zy : projection.dx.yz;
        vec2 dy = upright ? projection.dy.zy : projection.dy.yz;
        color += projection.weights.x * textureGrad(albedoLayers, vec3(uv, slice), dx, dy).rgb;
    }
    if (projection.weights.y > 0.0) {
        color += projection.weights.y *
            textureGrad(albedoLayers, vec3(projection.uv.xz, slice), projection.dx.xz, projection.dy.xz).rgb;
    }
    if (projection.weights.z > 0.0) {
        color += projection.weights.z *
            textureGrad(albedoLayers, vec3(projection.uv.xy, slice), projection.dx.xy, projection.dy.xy).rgb;
    }
    return color;
}

uvec4 readMaterial(ivec2 coordinate) {
    return uvec4(round(texelFetch(materialMaps, ivec3(coordinate, fragMapLayer), 0) * 255.0));
}

// CliffMaterial in the upload map describes the shading, never the texture
// index. The cliff pass returns premultiplied colour and regional coverage.
vec4 sampleTerrainLayer(uint layer, uint kind, TerrainProjection projection, bool regional) {
    if (regional && kind == 0u) return vec4(0.0);
    vec3 color = sampleAlbedo(layer, projection, regional);
    if (regional) {
        // Match the painted palette while preserving the archive's colour
        // variation, including the two different volcanic rock layers.
        if (kind == 2u) color = color * 1.29 + vec3(0.025, 0.032, 0.043);
        else if (kind == 3u) color *= 1.85;
        else if (kind == 4u) color *= vec3(2.65, 1.94, 1.74);
        else color *= 2.25;
    }
    return vec4(color, 1.0);
}

vec4 blendLayers(vec4 first, vec4 second, uint weight) {
    if (weight == 255u) return first;
    if (weight == 0u) return second;
    return mix(second, first, float(weight) / 255.0);
}

vec4 sampleMaterial(uvec4 s, TerrainProjection projection, bool regional) {
    if (s.z == 0u) return sampleTerrainLayer(s.y, s.w >> 4u, projection, regional);
    vec4 first = sampleTerrainLayer(s.x, s.w & 15u, projection, regional);
    if (s.z == 255u || s.x == s.y) return first;
    return blendLayers(first, sampleTerrainLayer(s.y, s.w >> 4u, projection, regional), s.z);
}

vec4 sampleDetail(TerrainProjection projection, bool regional) {
    ivec2 interior = textureSize(materialMaps, 0).xy - 2;
    // Base samples are texel centers. At a shared edge both sides interpolate
    // the same two columns, one of which lives in the neighbor gutter.
    vec2 grid = clamp(fragMapUv, 0.0, 1.0) * vec2(interior) + 0.5;
    ivec2 low = ivec2(grid);
    ivec2 high = low + 1;
    vec2 fraction = fract(grid);

    // Blend each categorical sample before applying spatial interpolation.
    uvec4 a = readMaterial(low);
    uvec4 b = readMaterial(ivec2(high.x, low.y));
    uvec4 c = readMaterial(ivec2(low.x, high.y));
    uvec4 d = readMaterial(high);
    if (regional && (a.w | b.w | c.w | d.w) == 0u) return vec4(0.0);
    // Identical layer pairs share UVs and explicit gradients. Keep all four
    // blend weights and the original interpolation order, including endpoints.
    vec4 row0, row1;
    if (a.xy == b.xy && a.xy == c.xy && a.xy == d.xy) {
        vec4 first = sampleTerrainLayer(a.x, a.w & 15u, projection, regional);
        if (a.x == a.y || (a.z == 255u && b.z == 255u && c.z == 255u && d.z == 255u)) {
            row0 = row1 = mix(first, first, fraction.x);
        } else {
            vec4 second = sampleTerrainLayer(a.y, a.w >> 4u, projection, regional);
            row0 = mix(blendLayers(first, second, a.z), blendLayers(first, second, b.z), fraction.x);
            row1 = mix(blendLayers(first, second, c.z), blendLayers(first, second, d.z), fraction.x);
        }
    } else {
        row0 = mix(sampleMaterial(a, projection, regional), sampleMaterial(b, projection, regional), fraction.x);
        row1 = mix(sampleMaterial(c, projection, regional), sampleMaterial(d, projection, regional), fraction.x);
    }
    return mix(row0, row1, fraction.y);
}

#include "terrain_meadow.glsl"

void main() {
    vec3 dx = dFdx(fragTerrainPosition);
    vec3 dy = dFdy(fragTerrainPosition);
    vec2 macroDx = dFdx(fragMacroUv);
    vec2 macroDy = dFdy(fragMacroUv);
    float worldDistance = distance(fragWorldPosition, ubo.cameraPosition.xyz) / ubo.cameraPosition.w;
    float footprint = max(length(dx.xz), length(dy.xz));
    float macroBlend = max(smoothstep(95.0, 340.0, worldDistance), smoothstep(2.5, 8.0, footprint));
    // A 1x1 white texture marks an unavailable macro map. Coverage is kept
    // in alpha so gaps in a terrain pack do not bleed black through the mips.
    vec4 macro = texture(macroAlbedo, fragMacroUv);
    if (textureSize(macroAlbedo, 0).x < 2 || macro.a < 1.0 / 255.0) macroBlend = 0.0;
    else if (mobileTerrain) macroBlend = 1.0;
    vec3 albedo = macro.rgb / max(macro.a, 1.0 / 255.0);

    float nearBlend = 1.0 - macroBlend;
    float middleBlend = smoothstep(0.2, 0.95, macroBlend);
    float strata = mobileTerrain ? 0.0 : middleBlend * rockBandFade(rockStrataFrequency, dx, dy);
    float chips = mobileTerrain ? 0.0 : middleBlend * rockBandFade(rockChipsFrequency, dx, dy);
    vec4 grass = vec4(0.0);
    if (material.waterSurface.x > 0.0) grass = textureGrad(grassGroundCover, fragMacroUv, macroDx, macroDy);
    float rock = 0.0;
    if ((paintedTerrain() || max(grass.a, max(nearBlend, max(strata, chips))) > 0.0) && textureSize(rockCoverage, 0).x >= 2) {
        vec4 coverage = textureGrad(rockCoverage, fragMacroUv, macroDx, macroDy);
        rock = clamp(coverage.r / max(coverage.a, 1.0 / 255.0), 0.0, 1.0);
    }

    vec3 geometricNormal = normalize(fragNormal);
    if (nearBlend > 0.0) {
        TerrainProjection projection = TerrainProjection(
            fragTerrainPosition / detailTileSize, dx / detailTileSize, dy / detailTileSize,
            rockProjectionWeights(geometricNormal, rock));
        albedo = mix(albedo, sampleDetail(projection, false).rgb, nearBlend);
    }

    vec3 gradient = vec3(0.0);
    float ambientVisibility = 1.0;
    float layoutRoadDirtMask = 0.0;
    float layoutRoadVergeMask = 0.0;
    float layoutRoadCanopyClear = 1.0;
    vec3 layoutRoadTint = vec3(1.0);
    vec4 roadSample = vec4(0.0);
#ifndef VULKCORE_LEGACY_ROAD_BRUSH
    if (!mobileTerrain || paintedTerrain()) roadSample = terrainRoadLayoutSample(fragTerrainPosition.xz);
#endif
#if !defined(VULKCORE_OHOS) && !defined(VULKCORE_LEGACY_ROAD_BRUSH)
    if (!paintedTerrain() && roadSample.w > 0.5 && roadSample.x < 2.25) {
        vec2 roadXZ = fragTerrainPosition.xz;
        float rNorm = roadSample.x;
        float broadBreak = roadFbm(roadXZ * 0.22 + vec2(3.7, -5.2));
        float midBreak = roadFbm(roadXZ * 0.68 + vec2(-14.3, 6.1));
        float fineBreak = roadGrassNoise(roadXZ * 1.45 + vec2(-12.4, 8.9));
        float clusterGrass = roadGrassClusters(roadXZ);
        float edgePerturb = (broadBreak - 0.5) * 0.62 + (midBreak - 0.5) * 0.24 + (fineBreak - 0.5) * 0.16;
        float warpedNorm = rNorm + edgePerturb;

        // Core dirt track with soft feathered shoulder fading smoothly out into grass.
        float outerDirt = 1.0 - smoothstep(0.60, 1.34, warpedNorm);
        // Subtle dual wheel tracks / footpath wear vs grassier center ridge.
        float trackFactor = smoothstep(0.18, 0.34, rNorm) * (1.0 - smoothstep(0.52, 0.78, rNorm));
        float centerRidge = 1.0 - smoothstep(0.0, 0.36, rNorm);
        // Living patches of grass poking through dirt (strongest in shoulders and center ridge).
        float innerGrassChance = mix(0.10, 0.42, centerRidge) + smoothstep(0.42, 1.16, warpedNorm) * 0.64;
        float roadGrassPatch = smoothstep(0.22, 0.74, clusterGrass * 0.72 + midBreak * 0.28 + (broadBreak - 0.5) * 0.35) *
            clamp(innerGrassChance, 0.0, 0.96);
        roadGrassPatch *= (1.0 - trackFactor * 0.66);
        layoutRoadDirtMask = clamp(outerDirt * (1.0 - roadGrassPatch * 0.84), 0.0, 1.0);
        // Wide transition zone for dry olive grass tint and sparse-to-dense canopy ramp.
        layoutRoadVergeMask = (1.0 - smoothstep(0.72, 2.02, warpedNorm)) * (1.0 - layoutRoadDirtMask * 0.45);
        float canopyRamp = smoothstep(0.48, 1.72, warpedNorm);
        float sparseCenterCanopy = roadGrassPatch * 0.55;
        layoutRoadCanopyClear = clamp(max(canopyRamp, sparseCenterCanopy) * (1.0 - layoutRoadDirtMask * 0.72), 0.0, 1.0);

        // Sample real BOTW dirt/mud, gravel/soil+stone, and grass layers from albedoLayers.
        vec2 uvA = roadXZ / 3.2;
        vec2 dxA = dx.xz / 3.2;
        vec2 dyA = dy.xz / 3.2;
        const mat2 tileRot = mat2(0.766, -0.643, 0.643, 0.766);
        vec2 uvB = (tileRot * roadXZ) / 5.4 + vec2(0.37, 0.61);
        vec2 dxB = (tileRot * dx.xz) / 5.4;
        vec2 dyB = (tileRot * dy.xz) / 5.4;

        int dirtIdx = int(round(material.waterSurface.y));
        int gravelIdx = int(round(material.waterSurface.z));
        int grassIdx = int(round(material.waterSurface.w));
        int layerCount = textureSize(albedoLayers, 0).z;

        vec3 gravelColor = vec3(0.24, 0.165, 0.095);
        if (gravelIdx >= 0 && gravelIdx < layerCount) {
            vec3 g0 = textureGrad(albedoLayers, vec3(uvA * 1.25, float(gravelIdx)), dxA * 1.25, dyA * 1.25).rgb;
            vec3 g1 = textureGrad(albedoLayers, vec3(uvB * 1.10, float(gravelIdx)), dxB * 1.10, dyB * 1.10).rgb;
            gravelColor = mix(g0, g1, 0.44);
        }

        vec3 dirtColor;
        if (dirtIdx >= 0 && dirtIdx < layerCount) {
            vec3 d0 = textureGrad(albedoLayers, vec3(uvA, float(dirtIdx)), dxA, dyA).rgb;
            vec3 d1 = textureGrad(albedoLayers, vec3(uvB, float(dirtIdx)), dxB, dyB).rgb;
            dirtColor = mix(d0, d1, 0.46);
        } else {
            // If only gravel/soil+stone is available, use it everywhere instead of flat untextured brown.
            dirtColor = gravelColor;
        }
        // Organic moisture / warm earthy soil-hue variation and slightly compacted darker wheel tracks.
        vec3 soilPatch = mix(vec3(0.98, 0.80, 0.62), vec3(1.24, 0.98, 0.74), broadBreak);
        float fineSoil = mix(0.90, 1.10, midBreak);
        dirtColor *= soilPatch * fineSoil * mix(1.0, 0.84, trackFactor);

        // Mix gravelly soil+stone texture softly across the center ridge, shoulders, and patches.
        vec3 warmedGravel = gravelColor * mix(vec3(1.08, 0.92, 0.74), vec3(1.16, 1.00, 0.82), broadBreak);
        float gravelMix = clamp(
            centerRidge * 0.62 +
            smoothstep(0.42, 1.05, rNorm) * 0.48 +
            smoothstep(0.32, 0.78, roadFbm(roadXZ * 0.34 + vec2(-9.1, 4.3))) * 0.54,
            0.0, 0.78
        );
        vec3 roadSurface = mix(dirtColor, warmedGravel, gravelMix * (1.0 - trackFactor * 0.45));

        // Blend grass patches smoothly into the dirt road surface (matching meadow tone).
        float mudGrassMix = smoothstep(0.10, 0.82, roadGrassPatch) * outerDirt;
        vec3 roadGrassTex;
        if (grassIdx >= 0 && grassIdx < layerCount) {
            vec3 gr0 = textureGrad(albedoLayers, vec3(uvA, float(grassIdx)), dxA, dyA).rgb;
            vec3 gr1 = textureGrad(albedoLayers, vec3(uvB, float(grassIdx)), dxB, dyB).rgb;
            roadGrassTex = mix(gr0, gr1, 0.45) * mix(vec3(0.94, 0.90, 0.72), vec3(1.04, 1.02, 0.88), midBreak);
        } else {
            roadGrassTex = mix(vec3(0.18, 0.24, 0.065), vec3(0.25, 0.31, 0.095), midBreak);
        }
        roadSurface = mix(roadSurface, roadGrassTex, mudGrassMix * 0.72);

        // Micro-relief normal perturbation for soil clods and grit (fades smoothly with distance).
        float roadDetailFade = 1.0 - smoothstep(26.0, 82.0, worldDistance);
        if (roadDetailFade > 0.0 && layoutRoadDirtMask > 0.01) {
            float hC = roadFbm(roadXZ * 3.1);
            float hX = roadFbm(roadXZ * 3.1 + vec2(0.08, 0.0));
            float hZ = roadFbm(roadXZ * 3.1 + vec2(0.0, 0.08));
            gradient += vec3(hX - hC, 0.0, hZ - hC) * (2.10 * roadDetailFade * layoutRoadDirtMask);
        }

        // Preserve steep cliff rock where a road crosses rock outcrops.
        float roadRockKeep = 1.0 - smoothstep(0.45, 0.88, rock);
        float finalRoadBlend = layoutRoadDirtMask * roadRockKeep;
        albedo = mix(albedo, roadSurface, finalRoadBlend);
        // Dusty olive-ochre ground tint on the grassy verge transitioning out of the road.
        layoutRoadTint = mix(vec3(1.0), vec3(1.12, 0.92, 0.58), layoutRoadVergeMask * 0.62);
    }
#endif
    if (!mobileTerrain && !paintedTerrain() && rock > 0.0) {
        float grain = nearBlend * rockBandFade(vec3(rockGrainFrequency), dx, dy);
        if (grain > 0.0) {
            gradient += 0.32 * grain * rock * rockGrainGradient(fragTerrainPosition * rockGrainFrequency,
                rockProjectionWeights(geometricNormal, 1.0));
        }
        if (strata > 0.0) {
            applyRockBand(rockNoise3D(fragTerrainPosition * rockStrataFrequency),
                rockStrataFrequency, rock * strata, vec3(1.25, 0.34, 0.18), gradient, albedo, ambientVisibility);
        }
        if (chips > 0.0) {
            applyRockBand(rockNoise3D(fragTerrainPosition * rockChipsFrequency + vec3(36.2, -9.3, 15.8)),
                rockChipsFrequency, rock * chips, vec3(0.55, 0.39, 0.10), gradient, albedo, ambientVisibility);
        }
    }

    // Apply the height gradients along the surface. Shadow sampling uses
    // the mesh normal so fine detail cannot displace or bias the shadow.
    vec3 normal = normalize(geometricNormal - (gradient - geometricNormal * dot(gradient, geometricNormal)));
    vec3 lightDirection = normalize(ubo.sunLightDirection.xyz);
    float diffuse = max(dot(normal, lightDirection), 0.0);
    float visibility = mobileTerrain ? 1.0 : sunVisibility(fragWorldPosition, geometricNormal);
    float contactShadow = mobileTerrain ? 0.0 : sunShadowContactFactor(fragWorldPosition, geometricNormal);
    if (!mobileTerrain && ubo.playerPosition.w > 0.5) {
        float sceneScale = max(abs(ubo.cameraPosition.w), 1e-8);
        vec3 deltaWorld = (fragWorldPosition - ubo.playerPosition.xyz) / sceneScale;
        float footRadial = 1.0 - smoothstep(0.18, 0.88, length(deltaWorld.xz));
        float footVertical = 1.0 - smoothstep(0.35, 1.35, abs(deltaWorld.y));
        contactShadow = max(contactShadow, footRadial * footVertical * 0.82);
    }
    if (paintedTerrain()) {
#ifdef VULKCORE_LEGACY_ROAD_BRUSH
        vec3 roads = terrainRoadWeights(fragTerrainPosition.xz);
        layoutRoadCanopyClear = 1.0 - clamp(dot(roads, vec3(material.metallic, 1.0, 1.0)), 0.0, 1.0);
#endif
        vec3 paint = paintedLand(fragTerrainPosition, normal, dx, dy, worldDistance, albedo, rock, grass,
            layoutRoadCanopyClear, roadSample, visibility, effectPointLighting(fragWorldPosition, normal));
        paint *= mix(vec3(1.0), vec3(0.70, 0.78, 0.86), contactShadow);
        outColor = vec4(applySceneFog(paint * material.baseColor.rgb, sceneFogAt(fragWorldPosition, true)), material.opacity);
#ifdef VULKCORE_SNAPSHOT
        snapshotColor = outColor;
#endif
        return;
    }
    visibility *= skyCloudSunTransmission(fragWorldPosition);
    vec3 ambient = ubo.ambientLight.rgb * ubo.ambientLight.a;
    vec3 sunlight = ubo.sunLightColor.rgb * ubo.sunLightDirection.w * visibility;
    vec3 pointLight = effectPointLighting(fragWorldPosition, normal);
    vec3 groundContactTint = mix(vec3(1.0), vec3(0.70, 0.78, 0.86), contactShadow);
    vec3 groundColor = albedo * (ambient * ambientVisibility * groundContactTint + sunlight * diffuse + pointLight);
    if (grass.a > 1.0 / 255.0) {
        // Match the cards as they shrink, then transition to the native ground texture.
        float distanceBlend = smoothstep(material.waterFlow.x * 0.65, material.waterFlow.z, worldDistance);
        float farBlend = smoothstep(material.waterFlow.w, material.waterFlow.w * 2.8, worldDistance);
        float rockMask = smoothstep(0.15, 0.75, rock);
        float canopy = mix(mix(0.78, 0.94, distanceBlend), 0.14, farBlend) * (1.0 - rockMask);
        float roadClear = 1.0;
#ifdef VULKCORE_LEGACY_ROAD_BRUSH
        vec3 roads = terrainRoadWeights(fragTerrainPosition.xz);
        float roadMask = clamp(dot(roads, vec3(material.metallic, 1.0, 1.0)), 0.0, 1.0);
        roadClear = 1.0 - roadMask;
        canopy *= roadClear;
#elif !defined(VULKCORE_OHOS)
        roadClear = layoutRoadCanopyClear;
        canopy *= roadClear;
#endif
        float slopeFacing = dot(geometricNormal, lightDirection);
        float slopeSunMask = smoothstep(-0.25, 0.65, slopeFacing) * visibility;
        float canopyDiffuse = meadowDiffuse(slopeFacing);
        vec3 canopyLight = meadowLighting(ambient, sunlight * canopyDiffuse, pointLight,
            visibility * mix(0.65, 1.0, slopeSunMask), contactShadow);
        vec3 macroPatch = meadowMacroTint(fragTerrainPosition.xz);
        vec3 brushwork = meadowGroundBrushwork(fragTerrainPosition.xz, farBlend);
        // Deepen the close under-canopy soil/root bed slightly so foreground blades pop in 3D depth.
        vec3 rootBedTint = mix(vec3(0.68, 0.82, 0.72), vec3(1.0), smoothstep(0.0, 0.55, distanceBlend));
        // The sampled RGB is already linear. Calibrate the tint before reapplying coverage.
        vec3 canopyAlbedo = meadowAlbedo(grass.rgb / grass.a) * macroPatch * brushwork * rootBedTint * layoutRoadTint;
        vec3 canopyColor = canopyAlbedo * canopyLight;
        float terrainWindGust = meadowWindGust(fragTerrainPosition.xz, ubo.time.w);
        canopyColor *= meadowWindWaveTint(terrainWindGust, 0.72 * (1.0 - farBlend * 0.45), visibility);
        canopyColor = meadowPastelLift(canopyColor, worldDistance, slopeSunMask);
        float lawnMask = (1.0 - rockMask) * roadClear * grass.a;
        groundColor *= mix(vec3(1.0), brushwork * mix(vec3(1.0), macroPatch, 0.45),
            lawnMask * (1.0 - canopy) * 0.65);
        groundColor = mix(groundColor, canopyColor, canopy * grass.a);
        // Subtle crevice AO along the rock-to-grass seam so grass tufts sit grounded beside rock ledges.
        float rockGrassSeam = 4.0 * rockMask * (1.0 - rockMask) *
            smoothstep(0.05, 0.45, grass.a) * roadClear * (1.0 - farBlend * 0.60);
        groundColor *= mix(vec3(1.0), vec3(0.84, 0.86, 0.88), rockGrassSeam);
    }
    vec3 cameraRay = fragWorldPosition - ubo.cameraPosition.xyz;
    AtmosphereSample fog = mobileTerrain
        ? distanceFogAt(cameraRay / max(length(cameraRay), 1e-8), worldDistance, true)
        : sceneFogAt(fragWorldPosition, true);
    outColor = vec4(applySceneFog(groundColor * material.baseColor.rgb, fog), material.opacity);
#ifdef VULKCORE_SNAPSHOT
    snapshotColor = outColor;
#endif
}
