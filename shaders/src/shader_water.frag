#version 450
#extension GL_GOOGLE_include_directive : require

// 常规水面。组合程序波、可选法线贴图、地形水流数据与不透明场景颜色快照。

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in vec3 fragNormal;
layout(location = 2) in vec4 fragVertexColor;
layout(location = 3) in vec3 fragWorldPosition;

#include "scene_fog.glsl"
#include "effect_lighting.glsl"
#include "sun_shadow.glsl"
#include "water_optics.glsl"

layout(early_fragment_tests) in;
layout(set = 0, binding = 1) uniform sampler2D textureSampler;
layout(set = 0, binding = 3) uniform sampler2D normalTexture;
layout(set = 0, binding = 4) uniform sampler2D specularTexture;
layout(set = 0, binding = 6) uniform sampler2DArray waterPalette;
layout(set = 0, binding = 7) uniform sampler2DArray waterWaves;
const uint terrainWaterFlag = 1u << 27;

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

layout(location = 0) out vec4 outColor;

// UV 在流向上随时间偏移。不同方向的正弦分量叠加出主波纹，额外分量控制扰动。
float waveHeight(
    vec2 uv,
    float time,
    vec2 flowDirection,
    float flowSpeed,
    float flowTurbulence,
    float waveScale
) {
    vec2 movingUv = uv * waveScale + flowDirection * flowSpeed * time * 0.12;
    float waveA = sin(dot(movingUv, vec2(8.0, 5.0)) + time * 0.15);
    float waveB = sin(dot(movingUv, vec2(-4.0, 7.0)) - time * 0.1 + 1.4);
    float waveC = cos(dot(movingUv, vec2(13.0, -3.0)) + time * 0.08);
    float turbulenceWave = sin(dot(movingUv, vec2(-6.0, 11.0)) + time * 0.18);
    return waveA * 0.48 + waveB * 0.32 + waveC * 0.20 +
        turbulenceWave * flowTurbulence * 0.16;
}

// 与基础材质一致，用 UV 雅可比和位置差分构建场景空间的切线基。
// UV 退化时保留几何法线，以免求逆放大误差。
vec3 applyNormalMap(vec3 geometricNormal, vec3 worldPosition, vec2 uv) {
    vec3 positionDerivativeX = dFdx(worldPosition);
    vec3 positionDerivativeY = dFdy(worldPosition);
    vec2 uvDerivativeX = dFdx(uv);
    vec2 uvDerivativeY = dFdy(uv);
    float determinant = uvDerivativeX.x * uvDerivativeY.y -
        uvDerivativeX.y * uvDerivativeY.x;
    if (abs(determinant) < 0.0001) {
        return normalize(geometricNormal);
    }

    vec3 tangent = normalize(
        (positionDerivativeX * uvDerivativeY.y - positionDerivativeY * uvDerivativeX.y) /
        determinant
    );
    tangent = normalize(tangent - geometricNormal * dot(geometricNormal, tangent));
    vec3 bitangent = normalize(cross(geometricNormal, tangent));
    vec3 tangentNormal = texture(normalTexture, uv).xyz * 2.0 - 1.0;
    return normalize(
        tangent * tangentNormal.x +
        bitangent * tangentNormal.y +
        geometricNormal * tangentNormal.z
    );
}

void main() {
    float time = ubo.time.w;
    float directionLength = length(material.waterFlow.xy);
    vec2 flowDirection = directionLength > 0.001
        ? material.waterFlow.xy / directionLength
        : vec2(0.0, 1.0);
    float flowSpeed = max(material.waterFlow.z, 0.0);
    float flowStrength = max(material.waterFlow.w, 0.0);
    float flowTurbulence = clamp(material.waterSurface.x, 0.0, 1.0);
    float waveScale = max(material.waterSurface.y, 0.1);
    vec2 flowOffset = flowDirection * flowSpeed * time * 0.12;

    // terrain_water 网格把有符号流速编码到顶点色 RG。
    // 有足够的局部流速才覆盖材质方向，静水区域保留材质默认流向。
    vec2 extmFlow = fragVertexColor.rg * 2.0 - 1.0;
    float extmFlowLength = length(extmFlow);
    bool terrainWater = (material.textureFlags & terrainWaterFlag) != 0u;
    if (terrainWater && extmFlowLength > 0.025) {
        flowDirection = normalize(extmFlow);
        flowSpeed = max(flowSpeed, min(extmFlowLength, 1.0) * 0.55);
        flowOffset = flowDirection * flowSpeed * time * 0.12;
    }
    float height = waveHeight(
        fragTexCoord,
        time,
        flowDirection,
        flowSpeed,
        flowTurbulence,
        waveScale
    );
    // 在 UV 的两个方向取前向有限差分。epsilon 固定，因此差值直接作为可调强度的斜率近似。
    float epsilon = 0.012;
    float slopeX = waveHeight(
        fragTexCoord + vec2(epsilon, 0.0), time, flowDirection,
        flowSpeed, flowTurbulence, waveScale
    ) - height;
    float slopeY = waveHeight(
        fragTexCoord + vec2(0.0, epsilon), time, flowDirection,
        flowSpeed, flowTurbulence, waveScale
    ) - height;

    // Y-up 水面用高度斜率的负值扰动场景法线的 XZ 分量。这样没有法线贴图也有细波。
    vec3 normal = normalize(fragNormal);
    if ((material.textureFlags & 2u) != 0u) {
        normal = applyNormalMap(normal, fragWorldPosition, fragTexCoord);
    }
    normal = normalize(normal + vec3(
        -slopeX * (0.75 + flowTurbulence * 0.7) * flowStrength,
        0.0,
        -slopeY * (0.75 + flowTurbulence * 0.7) * flowStrength
    ));
    vec3 viewDirection = normalize(ubo.cameraPosition.xyz - fragWorldPosition);
    if (dot(normal, viewDirection) < 0.0) normal = -normal;
    int waterMaterial = int(clamp(floor(fragVertexColor.b * 7.0 + 0.5), 0.0, 7.0));
    bool hasWaterMaps = terrainWater && textureSize(waterWaves, 0).z == 8;
    vec3 scatterColor = vec3(0.018, 0.12, 0.14);
    vec3 absorption = vec3(0.23, 0.105, 0.075);
    float rippleMask = height * 0.5 + 0.5;
    if (hasWaterMaps) {
        vec2 worldUv = daylightWorldPosition(fragWorldPosition).xz * waveScale;
        vec2 drift = flowDirection * flowSpeed * time * 0.22;
        vec3 first = texture(waterWaves, vec3(worldUv * 0.155 - drift, waterMaterial)).rgb;
        vec3 second = texture(waterWaves, vec3(worldUv.yx * vec2(-0.075, 0.075) + drift.yx * 0.43, waterMaterial)).rgb;
        vec2 ripple = (first.rg * 2.0 - 1.0) * 0.65 +
            (second.gr * 2.0 - 1.0) * vec2(0.35, -0.35);
        normal = normalize(normal + vec3(ripple.x, 0.0, ripple.y) * (0.17 * flowStrength));
        rippleMask = 0.65 * first.b + 0.35 * second.b;
        // The original table stores seven parameters per layer. Use two
        // color entries as tints for the fitted absorption/scatter model.
        vec3 bodyTint = texelFetch(waterPalette, ivec3(2, 0, waterMaterial), 0).rgb;
        vec3 filterTint = texelFetch(waterPalette, ivec3(3, 0, waterMaterial), 0).rgb;
        scatterColor *= mix(vec3(0.55), bodyTint, 0.55) * 1.45;
        absorption *= mix(vec3(1.35), vec3(0.65), filterTint);
    }
    if ((material.textureFlags & 1u) != 0u) {
        scatterColor *= mix(vec3(0.72), texture(textureSampler, fragTexCoord + flowOffset).rgb, 0.35);
    }
    scatterColor *= material.baseColor.rgb;

    vec3 lightDirection = normalize(ubo.sunLightDirection.xyz);
    vec3 ambient = ubo.ambientLight.rgb * ubo.ambientLight.a;
    vec3 sunlight = ubo.sunLightColor.rgb * ubo.sunLightDirection.w;
    float sunlightVisibility = sunVisibility(fragWorldPosition, sunReceiverNormal(fragWorldPosition));
    float illumination = max(dot(normal, lightDirection), 0.0) * sunlightVisibility;
    AtmosphereSample fog = sceneFogAt(fragWorldPosition);
    vec3 waterLight = ambient * 0.55 + sunlight * (illumination * 0.32) +
        effectPointLighting(fragWorldPosition, normal);

    vec2 screenUv = gl_FragCoord.xy * ubo.viewport.zw;
    WaterRefraction refraction = sampleWaterRefraction(screenUv, fragWorldPosition, normal, viewDirection);
    vec3 transmission = exp(-absorption * refraction.pathLength);
    vec3 scattered = applySceneFog(scatterColor * waterLight, fog);
    vec3 transmitted = mix(scattered, refraction.color, transmission);
    // Blend the actual reflected direction through the Fresnel term. Keep
    // the reflected sky/ridge subtle where the view looks down into the water.
    float roughness = clamp(material.roughness, 0.04, 1.0);
    float fresnel = waterFresnel(normal, viewDirection);
    vec3 reflected = waterReflection(fragWorldPosition, reflect(-viewDirection, normal), roughness);
    vec3 color = mix(transmitted, reflected, fresnel);

    vec3 halfwayDirection = normalize(lightDirection + viewDirection);
    float sparkle = pow(max(dot(normal, halfwayDirection), 0.0), mix(192.0, 24.0, roughness));
    float highlight = sparkle * (0.10 + rippleMask * 0.28) * sunlightVisibility *
        mix(1.0, 1.25, clamp(material.metallic, 0.0, 1.0));
    if ((material.textureFlags & 4u) != 0u) highlight *= texture(specularTexture, fragTexCoord).r;
    color += sunlight * highlight * fog.transmittance;
    if (terrainWater) {
        // A short depth band breaks into ripples when it meets the shore.
        float shore = smoothstep(0.025, 0.16, refraction.pathLength) *
            (1.0 - smoothstep(0.18, 0.95, refraction.pathLength));
        float foam = shore * smoothstep(0.12, 0.49, rippleMask) * 0.28;
        vec3 foamLight = mix(vec3(0.14, 0.22, 0.23), vec3(0.64, 0.79, 0.78), sunlightVisibility);
        color = mix(color, applySceneFog(foamLight, fog), foam);
    }
    outColor = vec4(color, clamp(material.opacity, 0.0, 1.0));
}
