#ifndef VULKCORE_SUN_SHADOW_GLSL
#define VULKCORE_SUN_SHADOW_GLSL

#include "scene_frame.glsl"

vec3 sunReceiverNormal(vec3 position) {
    // 插值法线用于着色，深度比较需要当前三角形的切平面。用位置导数恢复实际面法线。
    vec3 dx = dFdx(position);
    vec3 dy = dFdy(position);
    vec3 area = cross(dx / max(length(dx), 1e-15), dy / max(length(dy), 1e-15));
    return area * inversesqrt(max(dot(area, area), 1e-12));
}

#ifdef VULKCORE_SHADOW_PASS
// 投影版本只计算覆盖率，避免在写深度时读取同一张阴影图。
float sunVisibility(vec3 position, vec3 geometricNormal) {
    return 1.0;
}

float sunShadowContactFactor(vec3 position, vec3 geometricNormal) {
    return 0.0;
}
#else
layout(set = 0, binding = 10) uniform sampler2D sunShadowAtlas;

float sampleSunShadow(vec3 position, vec3 geometricNormal, int cascade) {
    mat4 lightProjection = ubo.sunShadowMatrices[cascade];
    vec3 light = (lightProjection * vec4(position, 1.0)).xyz;
    vec2 uv = light.xy * 0.5 + 0.5;
    if (light.z <= 0.0 || light.z >= 1.0 || any(lessThan(uv, vec2(0.0))) ||
        any(greaterThanEqual(uv, vec2(1.0)))) return 1.0;

    int size = int(ubo.sunShadowParams.z);
    ivec2 tile = ivec2(cascade % 2, cascade / 2) * size;
    vec2 pixelPosition = uv * float(size);
    ivec2 pixel = ivec2(pixelPosition);
    float depth = light.z - ubo.sunShadowBias[cascade];
    // 正交投影的三行给出光空间各轴及其缩放。由切平面 n·Δp=0 解出
    // 每个阴影像素偏移对应的深度变化，抑制斜面上邻域比较产生的自阴影条纹。
    vec2 slope = vec2(0.0);
    vec3 depthAxis = vec3(lightProjection[0][2], lightProjection[1][2], lightProjection[2][2]);
    float facing = dot(geometricNormal, normalize(depthAxis));
    if (abs(facing) > 0.13) {
        vec3 xAxis = vec3(lightProjection[0][0], lightProjection[1][0], lightProjection[2][0]);
        vec3 yAxis = vec3(lightProjection[0][1], lightProjection[1][1], lightProjection[2][1]);
        vec2 plane = vec2(dot(geometricNormal, xAxis) / dot(xAxis, xAxis),
                          dot(geometricNormal, yAxis) / dot(yAxis, yAxis));
        slope = -plane * (2.0 * length(depthAxis) / (float(size) * facing));
    }
    // PCF 对每个采样点做深度比较，再加权平均。采样点限制在本级瓦片内。
    // 草原近景随接收点在纹素内的位置平移权重，避免移动时树影和岩石边缘逐格跳动。
    vec2 f = ubo.terrainStyle.x > 0.5 ? fract(pixelPosition) : vec2(0.5);
    vec3 weightX = vec3(1.0 - f.x, 1.0, f.x);
    vec3 weightY = vec3(1.0 - f.y, 1.0, f.y);
    float visible = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            ivec2 samplePixel = clamp(pixel + ivec2(x, y), ivec2(0), ivec2(size - 1));
            float blocker = texelFetch(sunShadowAtlas, tile + samplePixel, 0).r;
            float receiver = depth + dot(slope, vec2(samplePixel) + 0.5 - pixelPosition);
            visible += step(receiver, blocker) * weightX[x + 1] * weightY[y + 1];
        }
    }
    return visible * 0.25;
}

float sunVisibility(vec3 position, vec3 geometricNormal) {
    if (ubo.sunShadowParams.w == 0.0) return 1.0;
    float depth = -(ubo.view * vec4(position, 1.0)).z;
    vec2 split = ubo.sunShadowParams.xy;
    int cascade = depth < split.x ? 0 : (depth < split.y ? 1 : 2);
    float visibility = sampleSunShadow(position, geometricNormal, cascade);
    if (cascade < 2) {
        // 分级交界处混合两个深度图，避免清晰度突然跳变。
        float blend = smoothstep(split[cascade] * 0.88, split[cascade], depth);
        if (blend > 0.0) {
            visibility = mix(visibility, sampleSunShadow(position, geometricNormal, cascade + 1), blend);
        }
    }
    return visibility;
}

// 复用近景 Cascade 0 阴影图估算局部接触遮蔽（树根、岩底、角色脚底等近距遮挡体）。
float sunShadowContactFactor(vec3 position, vec3 geometricNormal) {
    if (ubo.sunShadowParams.w == 0.0) return 0.0;
    float viewDepth = -(ubo.view * vec4(position, 1.0)).z;
    float split0 = ubo.sunShadowParams.x;
    float rangeFade = 1.0 - smoothstep(split0 * 0.72, split0 * 0.96, viewDepth);
    if (rangeFade <= 0.0) return 0.0;

    mat4 lightProjection = ubo.sunShadowMatrices[0];
    vec3 light = (lightProjection * vec4(position, 1.0)).xyz;
    vec2 uv = light.xy * 0.5 + 0.5;
    if (light.z <= 0.0 || light.z >= 1.0 || any(lessThan(uv, vec2(0.0))) ||
        any(greaterThanEqual(uv, vec2(1.0)))) return 0.0;

    int size = int(ubo.sunShadowParams.z);
    vec2 pixelPosition = uv * float(size);
    ivec2 pixel = ivec2(pixelPosition);
    float bias = ubo.sunShadowBias[0] * 2.0;

    vec3 depthAxis = vec3(lightProjection[0][2], lightProjection[1][2], lightProjection[2][2]);
    float depthScale = max(length(depthAxis) * max(ubo.cameraPosition.w, 1e-8), 1e-8);
    vec2 slope = vec2(0.0);
    float facing = dot(geometricNormal, normalize(depthAxis));
    if (abs(facing) > 0.13) {
        vec3 xAxis = vec3(lightProjection[0][0], lightProjection[1][0], lightProjection[2][0]);
        vec3 yAxis = vec3(lightProjection[0][1], lightProjection[1][1], lightProjection[2][1]);
        vec2 plane = vec2(dot(geometricNormal, xAxis) / dot(xAxis, xAxis),
                          dot(geometricNormal, yAxis) / dot(yAxis, yAxis));
        slope = -plane * (2.0 * length(depthAxis) / (float(size) * facing));
    }

    const ivec2 taps[5] = ivec2[5](
        ivec2(0, 0), ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1)
    );
    const float weights[5] = float[5](0.40, 0.15, 0.15, 0.15, 0.15);
    float contact = 0.0;
    for (int i = 0; i < 5; ++i) {
        ivec2 samplePixel = clamp(pixel + taps[i], ivec2(0), ivec2(size - 1));
        float blocker = texelFetch(sunShadowAtlas, samplePixel, 0).r;
        float receiver = light.z - bias + dot(slope, vec2(samplePixel) + 0.5 - pixelPosition);
        float delta = receiver - blocker;
        if (delta > 0.0) {
            float distMeters = delta / depthScale;
            float onset = smoothstep(0.10, 0.38, distMeters);
            float falloff = 1.0 - smoothstep(2.5, 9.0, distMeters);
            contact += onset * falloff * weights[i];
        }
    }
    return clamp(contact * rangeFade, 0.0, 1.0);
}
#endif

float sunVisibility(vec3 position) {
    return sunVisibility(position, vec3(0.0));
}
#endif
