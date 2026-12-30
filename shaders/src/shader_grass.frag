#version 450
#extension GL_GOOGLE_include_directive : require
#define VULKCORE_PAINTED_SPECIALIZATION

// 草叶与花卡的片元阶段。按实例渐隐，用草甸共享色调、透光近似和场景雾为植被着色。

layout(location = 0) in vec2 fragBladeUv;
layout(location = 1) in vec3 fragNormal;
layout(location = 2) in vec3 fragWorldPosition;
layout(location = 3) flat in float fragLod;
layout(location = 4) flat in float fragVariation;
layout(location = 5) flat in vec4 fragMapColor;
layout(location = 6) flat in float fragCanopyBlend;
layout(location = 7) flat in float fragWindGust;
layout(location = 8) flat in float fragClumpTint;
layout(location = 9) flat in vec4 fragFoot;

#include "scene_fog.glsl"
#include "sky_clouds.glsl"
#include "effect_lighting.glsl"
#include "meadow_shading.glsl"
#include "terrain_pasture.glsl"
#include "meadow_flower_colors.glsl"
#include "meadow_flower_disc.glsl"
#include "sun_shadow.glsl"
#include "sun_shadow_coverage.glsl"

layout(set = 0, binding = 1) uniform sampler2D textureSampler;
layout(set = 0, binding = 4) uniform sampler2D grassSpecular;
layout(set = 0, binding = 6) uniform sampler2DArray grassCrossAlbedo;
layout(set = 0, binding = 7) uniform sampler2DArray terrainDetailAlbedo;
layout(set = 0, binding = 9) uniform sampler2D grassBladeAlbedo;

layout(push_constant) uniform MaterialPushConstants {
    mat4 nodeTransform;
    vec4 baseColor;
    uint textureFlags;
    float ochreDirtRatio;
    float roughness;
    float opacity;
    vec4 waterFlow;
    vec4 waterSurface;
} material;

SUN_SHADOW_OUTPUT

float playerFootContactFactor(vec3 worldPos) {
    if (ubo.playerPosition.w <= 0.5) return 0.0;
    float sceneScale = max(abs(ubo.cameraPosition.w), 1e-8);
    vec3 deltaWorld = (worldPos - ubo.playerPosition.xyz) / sceneScale;
    float radial = 1.0 - smoothstep(0.18, 0.85, length(deltaWorld.xz));
    float vertical = 1.0 - smoothstep(0.32, 1.25, abs(deltaWorld.y));
    return radial * vertical * 0.58;
}

vec3 yellowFlower(vec2 uv) {
    // 在交叉卡片的局部 UV 中，用拉伸、旋转的椭圆拼出花瓣、花托和叶子，曲线阈值裁出茎。
    vec2 head = (uv - vec2(0.5, 0.924)) * vec2(1.0, 10.2);
    float centerPetal = length((head - vec2(0.015, 0.18)) / vec2(0.19, 0.24));
    vec2 outer = vec2(abs(head.x) - 0.21, head.y - 0.085);
    outer = mat2(0.80, -0.60, 0.60, 0.80) * outer;
    float outerPetals = length(outer / vec2(0.27, 0.165));
    float cup = length((head + vec2(0.0, 0.075)) / vec2(0.27, 0.165));
    if (min(min(centerPetal, outerPetals), cup) < 1.0) {
        float petalLight = smoothstep(-0.18, 0.32, head.y);
        return mix(vec3(0.54, 0.40, 0.035), vec3(0.70, 0.58, 0.11), petalLight);
    }
    float stem = 0.5 + 0.075 * sin(uv.y * 3.14159);
    if (uv.y < 0.922 && abs(uv.x - stem) < mix(0.030, 0.013, uv.y)) {
        return vec3(0.24, 0.39, 0.074);
    }
    vec2 leaf = (uv - vec2(0.61, 0.68)) * vec2(1.0, 4.5);
    leaf = mat2(0.7071, -0.7071, 0.7071, 0.7071) * leaf;
    if (length(leaf / vec2(0.25, 0.045)) < 1.0) return vec3(0.29, 0.45, 0.083);
    discard;
    return vec3(0.0);
}

void main() {
    vec3 shadowNormal = sunReceiverNormal(fragWorldPosition);
    if (!paintedVariant && fragLod > 5.5) {
        // Keep tiny crowns within their atlas cell even on the last ridge.
        float mip = min(textureQueryLod(textureSampler, fragBladeUv).x, 5.0);
        vec4 tree = textureLod(textureSampler, fragBladeUv, mip);
        if (tree.a < 0.43) discard;
        vec3 color = tree.rgb * mix(0.90, 1.10, fragVariation);
        SUN_SHADOW_COLOR(vec4(applySceneFog(color, sceneFogAt(fragWorldPosition, true)), material.opacity));
        return;
    }
    bool nearBlade = fragLod < 0.5;
    bool billboard = fragLod > 0.5 && fragLod < 1.5;
    bool smallYellowFlower = fragLod > 3.5; // GrassLod::YellowFlowerCard
    float bladeHeight = clamp(fragBladeUv.y, 0.0, 1.0);
    vec2 uv = vec2(fragBladeUv.x, 1.0 - bladeHeight);
    float variation = fragVariation;
    vec3 viewRay = ubo.cameraPosition.xyz - fragWorldPosition;
    vec3 normal = normalize(fragNormal);
    vec3 lightDirection = normalize(ubo.sunLightDirection.xyz);
    vec3 viewDirection = normalize(viewRay);
    float facing = dot(normal, lightDirection);
    // 看向光源时增强透光，且叶尖更亮。掠视两面都获得少量轮廓光。
    float backLight = pow(max(dot(viewDirection, -lightDirection), 0.0), 4.0) * (0.1 + bladeHeight * 0.14);
    float rim = pow(1.0 - abs(dot(normal, viewDirection)), 2.5) * 0.065;
    vec3 ambient = max(ubo.ambientLight.rgb, vec3(0.0)) * max(ubo.ambientLight.a, 0.0);
    vec3 sunlight = max(ubo.sunLightColor.rgb, vec3(0.0)) * max(ubo.sunLightDirection.w, 0.0);

    if (!paintedVariant && fragLod > 4.5) { // GrassLod::TerrainDetail
        if (fragCanopyBlend == 5.0) {
            vec3 foot, tip, heart;
            flowerColors(variation, fragMapColor.x, foot, tip, heart);
            vec3 paint = flowerDisc(fragBladeUv * 2.0 - 1.0, variation, fragMapColor.y, foot, tip, heart);
            float sun = sunVisibility(fragWorldPosition, shadowNormal);
            float lit = mix(0.2, 1.0, sun) * clamp(0.78 + 0.22 * facing, 0.0, 1.0);
            vec3 color = pastureLight(paint, lit) + paint * (effectPointLighting(fragWorldPosition, normal) + backLight);
            SUN_SHADOW_COLOR(vec4(applySceneFog(color * material.baseColor.rgb, sceneFogAt(fragWorldPosition)), material.opacity));
            return;
        }
        bool stem = fragCanopyBlend == 4.0;
        vec4 detail = stem ? vec4(0.022, 0.070, 0.012, 1.0)
            : texture(terrainDetailAlbedo, vec3(uv, fragVariation));
        float detailUvWidth = length(fwidth(uv));
        float detailAlphaWidth = fwidth(detail.a);
        float detailCutoff = mix(0.50, 0.54,
            smoothstep(0.08, 0.30, max(detailUvWidth, detailAlphaWidth * 0.45)));
        if (!stem && detail.a < detailCutoff) discard;
        bool stone = fragCanopyBlend == 3.0;
        float formShade = 1.0;
        if (stone) {
            // Give each stone an organic rounded pebble outline, directional dome shading,
            // and a soft crevice edge where it nests into the road dirt.
            vec2 pebble = uv * 2.0 - 1.0;
            float angle = fragVariation * 2.39996 + 0.7;
            float warp = 0.055 * sin(pebble.x * 9.0 + pebble.y * 6.0 + angle) +
                0.035 * cos(pebble.x * 5.0 - pebble.y * 11.0 - angle * 0.7);
            float radius = length(pebble * vec2(1.06, 1.12)) + warp;
            if (radius > 1.0) discard;
            vec2 sunXZ = normalize(ubo.sunLightDirection.xz + vec2(1e-4, 0.0));
            float domeLight = clamp(0.5 + 0.5 * dot(normalize(pebble + vec2(1e-4)), sunXZ), 0.0, 1.0);
            float rimAo = mix(1.12, 0.66, smoothstep(0.32, 1.0, radius));
            formShade = rimAo * mix(0.86, 1.12, domeLight);
            // Harmonize extreme stone swatch colors softly with the warm dirt road bed.
            detail.rgb = mix(detail.rgb, vec3(0.24, 0.22, 0.19), 0.22);
        }
        float sunVis = sunVisibility(fragWorldPosition, shadowNormal) * skyCloudSunTransmission(fragWorldPosition);
        float detailContact = max(
            sunShadowContactFactor(fragWorldPosition, shadowNormal),
            playerFootContactFactor(fragWorldPosition)
        );
        sunlight *= sunVis;
        bool onGround = fragCanopyBlend == 2.0 || stone;
        bool petal = fragCanopyBlend == 1.0;
        float detailDiffuse = onGround ? max(facing, 0.0) : mix(0.42, 0.75, abs(facing));
        vec3 detailTint = vec3(1.0);
        if (!onGround && !petal) {
            detailTint *= mix(vec3(0.60, 0.68, 0.74), vec3(1.0), smoothstep(0.0, 0.45, bladeHeight));
        }
        float shade = 1.0 - clamp(sunVis, 0.0, 1.0);
        vec3 detailContactTint = mix(vec3(1.0), vec3(0.68, 0.76, 0.84), detailContact);
        vec3 detailAmbient = ambient * 0.72 * mix(vec3(1.0), vec3(0.82, 0.99, 1.22), shade) * detailContactTint;
        vec3 detailTranslucency = vec3(0.0);
        if (!onGround && !stem) {
            float petalMask = petal ? 1.0 : smoothstep(0.35, 0.95, bladeHeight);
            float transDir = pow(clamp(dot(viewDirection, -lightDirection + normal * 0.35), 0.0, 1.0), 3.0);
            detailTranslucency = sunlight * vec3(1.18, 1.05, 0.72) * (transDir * 0.42 + 0.06) * petalMask;
        }
        vec3 lighting = detailAmbient + sunlight * detailDiffuse + detailTranslucency +
            effectPointLighting(fragWorldPosition, normal);
        if (paintedTerrain() && !onGround) {
            lighting = pastureLight(vec3(1.0), sunVis * (0.85 + 0.15 * abs(facing))) + effectPointLighting(fragWorldPosition, normal);
        }
        vec3 color = detail.rgb * detailTint * formShade * material.baseColor.rgb * lighting;
        SUN_SHADOW_COLOR(vec4(applySceneFog(color, sceneFogAt(fragWorldPosition)), material.opacity));
        return;
    }

    if (paintedVariant || nearBlade || billboard) {
        if (paintedTerrain()) {
            // Sample light at the foot for a consistent silhouette from root to tip.
            float light = sunVisibility(fragFoot.xyz, normal) * smoothstep(0.03, 0.61, facing);
            float through = pow(max(0.0, dot(-viewDirection, lightDirection)), 3.0) * bladeHeight;
            vec3 tip = bladeTip(fragClumpTint, variation, fragWindGust, fragFoot.w);
            tip = mix(tip, vec3(0.68, 0.69, 0.18), fragMapColor.a * 0.70);
            vec3 paint = bladePaint(fragMapColor.rgb, tip, bladeHeight, fragCanopyBlend);
            vec3 c = pastureLight(paint, light) + vec3(0.42, 0.55, 0.06) * through * light;
            c += paint * effectPointLighting(fragFoot.xyz, normal) * (0.5 + bladeHeight);
            c *= 1.0 - playerFootContactFactor(fragFoot.xyz) * (1.0 - 0.75 * bladeHeight);
            SUN_SHADOW_COLOR(vec4(applySceneFog(c * material.baseColor.rgb,
                sceneFogAt(fragWorldPosition, true)), material.opacity));
            return;
        }
        vec3 albedo;
        float edgeStabilize = 1.0;
        if (billboard) {
            vec4 sampleColor = texture(grassCrossAlbedo, vec3(uv, step(0.5, variation)));
            float uvWidth = length(fwidth(uv));
            float alphaWidth = fwidth(sampleColor.a);
            float cutoff = mix(0.36, 0.41, smoothstep(0.08, 0.30, uvWidth));
            if (sampleColor.a < cutoff) discard;
            edgeStabilize = clamp((sampleColor.a - cutoff) / max(alphaWidth * 1.35, 0.10), 0.0, 1.0);
            albedo = sampleColor.rgb;
        } else {
            albedo = texture(grassBladeAlbedo, uv).rgb;
        }
        vec3 groundFacingNormal = dot(shadowNormal, normal) < 0.0 ? -shadowNormal : shadowNormal;
        vec3 shadowBasis = normalize(mix(normal, groundFacingNormal, 0.23));
        float sunVis = sunVisibility(fragWorldPosition, shadowBasis) *
            skyCloudSunTransmission(fragWorldPosition);
        float footContact = playerFootContactFactor(fragWorldPosition) * (1.0 - bladeHeight * 0.28);
        float contactShadow = max(
            sunShadowContactFactor(fragWorldPosition, shadowBasis) * (1.0 - bladeHeight * 0.22),
            footContact
        );
        sunlight *= sunVis * mix(1.0, 0.76, footContact);
        vec3 pointLight = effectPointLighting(fragWorldPosition, normal);
        vec3 bladeNormal = nearBlade ? normalize(mix(normal, gl_FrontFacing ? normal : -normal, 0.42)) : normal;
        float bladeFacing = dot(bladeNormal, lightDirection);
        float sunFaceMask = smoothstep(-0.35, 0.55, bladeFacing) * sunVis;
        float diffuse = meadowDiffuse(bladeFacing) + rim * 0.32;
        vec3 halfDirection = normalize(lightDirection + viewDirection);
        float specularMask = texture(grassSpecular, vec2(billboard ? 0.5 : uv.x, uv.y)).r;
        float specular = specularMask * pow(max(dot(bladeNormal, halfDirection), 0.0), 22.0) * 0.085 * smoothstep(0.25, 0.95, bladeHeight);
        vec3 color;
        if (fragMapColor.a > 0.0) {
            // The root uses the calibrated linear map tint. Texture contrast fades
            // in up the blade and is normalized by the visible texels' mean.
            const float bladeMeanLuminance = 0.07531;
            const float billboardMeanLuminance = 0.06509;
            float referenceLuminance = billboard ? billboardMeanLuminance : bladeMeanLuminance;
            float relativeLuminance = dot(albedo, vec3(0.2126, 0.7152, 0.0722)) / referenceLuminance;
            float textureContrast = 0.34 * smoothstep(0.0, 0.65, bladeHeight) * mix(0.45, 1.0, edgeStabilize);
            vec3 macroTint = meadowMacroTint(daylightWorldPosition(fragWorldPosition).xz);
            float roadVerge = clamp((1.0 - fragMapColor.a) / 0.85, 0.0, 1.0);
            vec3 rootAlbedo = meadowAlbedo(fragMapColor.rgb) * material.baseColor.rgb * macroTint;
            // Warm dry olive-ochre color gradient transitioning from meadow into the dirt road.
            vec3 dryVergeRoot = vec3(0.56, 0.44, 0.24);
            vec3 dryVergeTip = vec3(1.14, 0.88, 0.44);
            rootAlbedo = mix(rootAlbedo, rootAlbedo * mix(dryVergeRoot, dryVergeTip, smoothstep(0.0, 0.72, bladeHeight)),
                roadVerge * 0.88);
            float verticalWeight = billboard ? (1.0 - fragCanopyBlend) : 1.0;

            // Rich botanical root-to-tip gradient:
            // deep cool emerald base -> vibrant spring mid -> warm sunlit chartreuse tips (or cool jade in shade).
            vec3 rootGrad = mix(vec3(0.46, 0.66, 0.58), vec3(1.0), smoothstep(0.0, 0.56, bladeHeight));
            vec3 sunlitTip = vec3(1.16, 1.09, 0.96);
            vec3 shadedTip = vec3(0.90, 1.03, 1.18);
            vec3 tipTint = mix(vec3(1.0), mix(shadedTip, sunlitTip, sunFaceMask),
                smoothstep(0.28, 1.0, bladeHeight));

            // Distinct sunlit-side vs shaded-side hue shift across each clump and blade.
            vec3 faceHueTint = mix(vec3(0.74, 0.96, 1.18), vec3(1.05, 1.01, 0.96), sunFaceMask);
            vec3 clumpColor = mix(vec3(0.88, 0.97, 1.08), vec3(1.09, 1.04, 0.91), fragClumpTint);
            vec3 bladeVarTint = mix(vec3(0.94, 0.98, 1.03), vec3(1.06, 1.02, 0.95), variation);
            float clumpWeight = billboard ? (0.48 * verticalWeight) : 0.92;
            vec3 bladeColorMod = mix(vec3(1.0), rootGrad * tipTint * faceHueTint, verticalWeight) *
                mix(vec3(1.0), clumpColor * bladeVarTint, clumpWeight);

            // Warm yellow-green subsurface translucency when backlit or grazed by sunlight on upper tips.
            float sssDir = pow(clamp(dot(viewDirection, -lightDirection + normal * 0.35), 0.0, 1.0), 2.5);
            float backFaceBoost = gl_FrontFacing ? 1.0 : 1.45;
            float sssMask = (sssDir * 0.82 + 0.16) * smoothstep(0.20, 1.0, bladeHeight) *
                sunVis * verticalWeight * backFaceBoost;
            vec3 directSun = sunlight * (diffuse + specular) +
                sunlight * vec3(1.16, 1.12, 0.86) * (sssMask * 0.24);
            vec3 lighting = meadowLighting(ambient, directSun, pointLight, sunVis * mix(0.68, 1.0, sunFaceMask), contactShadow);
            float windHeight = smoothstep(0.14, 0.85, bladeHeight);
            color = rootAlbedo * bladeColorMod * mix(1.0, relativeLuminance, textureContrast) * lighting;
            color *= meadowWindWaveTint(fragWindGust, windHeight, sunVis);
            float viewDistWorld = length(viewRay) / max(abs(ubo.cameraPosition.w), 1e-8);
            color = meadowPastelLift(color, viewDistWorld, sunVis * mix(0.65, 1.0, sunFaceMask));
            color = mix(color, color * vec3(1.06, 0.82, 0.48), roadVerge * 0.48 * (1.0 - 0.30 * bladeHeight));
            if (billboard) {
                float groundFacing = dot(groundFacingNormal, lightDirection);
                float canopyDiffuse = meadowDiffuse(groundFacing);
                float canopySunFace = smoothstep(-0.30, 0.60, groundFacing) * sunVis;
                vec3 canopyColor = rootAlbedo * meadowLighting(ambient, sunlight * canopyDiffuse, pointLight,
                    sunVis * mix(0.72, 1.0, canopySunFace), contactShadow);
                canopyColor *= meadowWindWaveTint(fragWindGust, 0.72, sunVis);
                canopyColor = meadowPastelLift(canopyColor, viewDistWorld, canopySunFace);
                color = mix(color, canopyColor, fragCanopyBlend);
            }
        } else {
            // Texture-only grass keeps its original exposure.
            vec3 lighting = ambient + sunlight * (diffuse + backLight * 0.35) + pointLight;
            color = albedo * 2.8 * material.baseColor.rgb * lighting + sunlight * specular;
        }
        SUN_SHADOW_COLOR(vec4(applySceneFog(color, sceneFogAt(fragWorldPosition, true)), material.opacity));
        return;
    }

    vec3 albedo;
    if (smallYellowFlower) {
        albedo = yellowFlower(fragBladeUv) * mix(0.97, 1.03, variation);
    } else {
        if ((material.textureFlags & 1u) == 0u) discard;
        vec4 flower = texture(textureSampler, uv);
        if (flower.a < 0.54) discard;
        albedo = flower.rgb * mix(0.94, 1.04, variation);
    }
    float flowerFacing = abs(facing);
    float flowerDiffuse = smallYellowFlower
        ? mix(0.63, 0.98, smoothstep(0.20, 0.84, flowerFacing))
        : (flowerFacing < 0.32 ? 0.72 : (flowerFacing < 0.67 ? 0.91 : 1.12));
    float flowerSunVis = sunVisibility(fragWorldPosition, shadowNormal) * skyCloudSunTransmission(fragWorldPosition);
    float flowerContact = max(
        sunShadowContactFactor(fragWorldPosition, shadowNormal),
        playerFootContactFactor(fragWorldPosition)
    );
    sunlight *= flowerSunVis;
    float flowerShade = 1.0 - clamp(flowerSunVis, 0.0, 1.0);
    vec3 flowerContactTint = mix(vec3(1.0), vec3(0.68, 0.76, 0.84), flowerContact);
    vec3 flowerAmbient = ambient * 0.72 * mix(vec3(1.0), vec3(0.82, 0.99, 1.22), flowerShade) * flowerContactTint;
    vec3 flowerRootAo = mix(vec3(0.62, 0.70, 0.76), vec3(1.0), smoothstep(0.0, 0.45, bladeHeight));
    vec3 lighting = flowerAmbient + sunlight * (flowerDiffuse + backLight + rim) +
        effectPointLighting(fragWorldPosition, normal);
    vec3 finalColor = albedo * flowerRootAo * lighting + vec3(0.045, 0.034, 0.004) * bladeHeight * backLight;
    SUN_SHADOW_COLOR(vec4(applySceneFog(finalColor * material.baseColor.rgb,
        sceneFogAt(fragWorldPosition)), material.opacity));
}
