#version 450
#extension GL_GOOGLE_include_directive : require

// 在天空背景中合成大气散射、太阳盘与云雾。

#include "scene_fog.glsl"
#include "sky_atmosphere.glsl"
#include "sky_clouds.glsl"
#include "solar_disk.glsl"

// 先做深度测试，可跳过已被近处几何遮挡的天空和椭球相交计算。
layout(early_fragment_tests) in;
layout(location = 0) in vec3 fragWorldRay;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 1) uniform sampler2D skyboxTexture;

const float PI = 3.14159265358979323846;

void main() {
    vec3 ray = normalize(fragWorldRay);
    vec3 sun = normalize(ubo.sunLightDirection.xyz);
    vec3 sunlight = ubo.sunLightColor.rgb * ubo.sunLightDirection.w;
    float sunCosine = clamp(dot(ray, sun), -1.0, 1.0);

    // fwidth 估算像素的角宽，使日盘的轮廓平滑。
    float sunDistance = length(ray - sun);
    float edge = max(0.001, fwidth(sunDistance));
    float disk = 1.0 - smoothstep(solarDiskRadius - edge, solarDiskRadius + edge, sunDistance);
    float sunVisibility = solarElevationFade(sun.y);
    vec3 diskLight = sunlight * vec3(1.0, 0.97, 0.86) * sunVisibility;

    vec3 color;
    if (ubo.terrainStyle.x > 0.5 && ubo.daylight.w < 0.5 && sun.y > 0.0) {
        // 草原只调整晴空底色，云层与其他场景共用同一套体积云渲染。
        float h = max(0.0, ray.y);
        float toward = max(sunCosine, 0.0);
        vec3 sky = mix(vec3(0.020,0.225,0.640), vec3(0.090,0.470,0.870), exp(-2.8 * h));
        sky = mix(sky, vec3(0.62,0.85,0.95), exp(-5.2 * h) * 0.95);
        sky = mix(sky, vec3(1.02,0.99,0.88), pow(toward, 7.0) * 0.52 + pow(toward, 60.0) * 0.45);
        sky = mix(sky, vec3(3.2,2.9,2.3), smoothstep(0.99930, 0.99965, toward));
        color = sky * smoothstep(0.0, 0.32, sun.y) * clamp(0.55 * ubo.sunLightDirection.w, 0.0, 1.0);
    } else if (ubo.daylight.w > 0.5) {
        // 显式指定的旧场景贴图保留原有纬向渐变和合成方式。
        float latitude = acos(clamp(ray.y, -1.0, 1.0)) / PI;
        vec3 palette = texture(skyboxTexture, vec2(0.5, latitude)).rgb;
        vec3 scattered = applySceneFog(palette, daylightAt(ray, 0.0, 48000.0));
        color = mix(palette, scattered, 0.35) +
            diskLight * (2.8 * disk + 0.18 * miePhase(sunCosine, 0.91));
    } else {
        float cameraHeight = daylightWorldPosition(ubo.cameraPosition.xyz).y;
        AtmosphereSample sky = integrateSkyAtmosphere(cameraHeight, ray, sun, sunlight);
        color = sky.inscatter + diskLight * (2.8 * disk) * sky.transmittance;

        // BOTW midday multi-scattering sky dome lift: bright cerulean mid-sky grading
        // cleanly into airy pale icy-cyan at the horizon while preserving sunset/night physics.
        float daylightFactor = smoothstep(0.05, 0.35, sun.y) *
            clamp(max(sunlight.r, max(sunlight.g, sunlight.b)) * 0.55, 0.0, 1.0);
        if (daylightFactor > 0.0) {
            float elev = clamp(ray.y, 0.0, 1.0);
            vec3 botwHorizon = vec3(0.56, 0.85, 0.92);
            vec3 botwMidSky  = vec3(0.36, 0.65, 0.84);
            vec3 botwZenith  = vec3(0.20, 0.50, 0.80);
            vec3 botwDome = mix(botwHorizon, botwMidSky, smoothstep(0.0, 0.15, elev));
            botwDome = mix(botwDome, botwZenith, smoothstep(0.14, 0.68, elev));
            float sunHalo = pow(max(sunCosine, 0.0), 6.0) * 0.10 + pow(max(sunCosine, 0.0), 28.0) * 0.16;
            botwDome += vec3(1.0, 0.98, 0.92) * sunHalo;
            color = mix(color, botwDome + diskLight * (2.2 * disk) * sky.transmittance, daylightFactor * 0.85);
        }
    }

    color = compositeSkyClouds(color, ray, sun, sunlight);
    const float skyMistDistance = 1600.0;
    outColor = vec4(applySceneFog(color, sceneMistAt(ray, skyMistDistance)), 1.0);
}
