#version 450
#extension GL_GOOGLE_include_directive : require

// 水面泡沫预设，用浅水深度带限制泡沫。

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in vec3 fragNormal;
layout(location = 2) in vec4 fragVertexColor;
layout(location = 3) in vec3 fragWorldPosition;

#include "scene_fog.glsl"
#include "sun_shadow.glsl"
#include "water_optics.glsl"

layout(early_fragment_tests) in;
layout(set = 0, binding = 1) uniform sampler2D textureSampler;

layout(push_constant) uniform MaterialPushConstants {
    mat4 nodeTransform; vec4 baseColor; uint textureFlags;
    float metallic; float roughness; float opacity; vec4 waterFlow; vec4 waterSurface;
} material;
layout(location = 0) out vec4 outColor;

// 两组方向不同的波用同一时间流偏移，提供低成本的纹理和亮度变化。
float wave(vec2 uv) {
    vec2 direction = normalize(material.waterFlow.xy + vec2(0.0001));
    float speed = max(material.waterFlow.z, 0.0);
    float scale = max(material.waterSurface.y, 0.1);
    float time = ubo.time.w;
    vec2 moved = uv * scale + direction * speed * time * 0.12;
    return sin(dot(moved, vec2(14.0, 7.0)) + time * 0.2) * 0.55 +
        cos(dot(moved, vec2(-5.0, 16.0)) - time * 0.12) * 0.45;
}

void main() {
    float w = wave(fragTexCoord);
    vec3 normal = normalize(fragNormal + vec3(w * 0.08, -w * 0.05, 0.0));
    vec3 light = normalize(ubo.sunLightDirection.xyz);
    float sunlightVisibility = sunVisibility(fragWorldPosition, sunReceiverNormal(fragWorldPosition));
    float diffuse = max(dot(normal, light), 0.0) * sunlightVisibility;
    vec3 viewDirection = normalize(ubo.cameraPosition.xyz - fragWorldPosition);
    if (dot(normal, viewDirection) < 0.0) normal = -normal;
    float fresnel = waterFresnel(normal, viewDirection);
    vec2 screenUv = gl_FragCoord.xy * ubo.viewport.zw;
    vec2 flow = material.waterFlow.xy * max(material.waterFlow.z, 0.0) * ubo.time.w * 0.03;
    vec3 movingTexture = vec3(1.0);
    if ((material.textureFlags & 1u) != 0u) movingTexture = texture(textureSampler, fragTexCoord + flow).rgb;
    vec3 water = mix(vec3(0.01, 0.12, 0.2), vec3(0.03, 0.48, 0.62), w * 0.22 + 0.5);
    water *= mix(vec3(0.85), movingTexture, 0.3) * material.baseColor.rgb * fragVertexColor.rgb;
    water *= 0.22 + diffuse * 0.78;
    WaterRefraction refraction = sampleWaterRefraction(screenUv, fragWorldPosition, normal, viewDirection);
    vec3 reflected = waterReflection(fragWorldPosition, reflect(-viewDirection, normal), material.roughness);
    AtmosphereSample fog = sceneFogAt(fragWorldPosition);
    water = mix(mix(applySceneFog(water, fog), refraction.color, 0.42), reflected, fresnel);

    float foam = (1.0 - smoothstep(0.1, 1.2, refraction.pathLength)) * (0.7 + 0.25 * w);
    foam *= 0.75 + 0.25 * sin(fragTexCoord.x * 45.0 + fragTexCoord.y * 31.0 + ubo.time.w * 2.0);
    vec3 foamLight = vec3(0.92, 0.98, 1.0) * mix(0.34, 1.0, sunlightVisibility);
    vec3 color = mix(water, applySceneFog(foamLight, fog), clamp(foam, 0.0, 1.0) * 0.82);
    outColor = vec4(color, (0.72 + fresnel * 0.2 + foam * 0.12) * material.opacity);
}
