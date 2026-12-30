// 距离雾与贴地浮雾。相机、片元使用归一化场景空间，雾参数使用原始单位。
#include "scene_frame.glsl"
#include "daylight_atmosphere.glsl"

float mistHash(vec2 cell) {
    vec3 p = fract(vec3(cell.xyx) * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}

float mistNoise(vec2 p) {
    vec2 cell = floor(p);
    vec2 f = fract(p);
    // 整数格点哈希后做三次平滑插值，使噪声在格边界处连续且一阶导数为零。
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mistHash(cell), mistHash(cell + vec2(1, 0)), f.x),
               mix(mistHash(cell + vec2(0, 1)), mistHash(cell + vec2(1, 1)), f.x), f.y);
}

float mistPuffOpacity(vec3 camera, vec3 direction, float distance, vec4 center, vec4 shape, vec2 drift) {
    // 先减中心再乘轴半径的倒数，把椭球变成单位球。射线参数仍是原始场景单位的距离。
    // 投影求最近点和弦长，避免逐步采样整条视线。edge <= 0 表示没有有效交段。
    vec3 origin = (camera - center.xyz) * shape.xyz;
    vec3 rayStep = direction * shape.xyz;
    float speedSquared = dot(rayStep, rayStep);
    float middle = -dot(origin, rayStep) / speedSquared;
    vec3 closest = origin + rayStep * middle;
    float edge = 1.0 - dot(closest, closest);
    if (edge <= 0.0) return 0.0;
    float halfPath = sqrt(edge / speedSquared);
    // 只保留相机到当前表面之间的交段，兼容相机位于雾内的情况。
    float entry = max(middle - halfPath, 0.0);
    float exit = min(middle + halfPath, distance);
    if (exit <= entry) return 0.0;
    float fraction = (exit - entry) / (2.0 * halfPath);

    // 在可见交段内取靠近球心的样本。两层随时间漂移的噪声打破规则的椭球轮廓。
    vec3 samplePoint = origin + rayStep * clamp(middle, entry, exit);
    vec2 noisePosition = samplePoint.xz * vec2(2.2, 2.8) + samplePoint.y * vec2(1.9, -1.2) + shape.w;
    float billows = 0.72 * mistNoise(noisePosition + drift) +
        0.28 * mistNoise(noisePosition * 2.63 - drift - vec2(4.5, 9.4));
    float profile = smoothstep(0.0, 0.58, edge) * smoothstep(0.22, 0.74, billows);
    return profile * smoothstep(0.0, 1.0, fraction) * center.w;
}

// CPU 在上传前裁剪数量。逐团相乘的是剩余透射率，重叠时自然趋近完全遮蔽。
float floatingMistOpacity(vec3 camera, vec3 direction, float distance) {
    int count = int(ubo.floatingMist.x);
    if (count == 0 || distance <= 65.0) return 0.0;
    vec2 drift = ubo.floatingMist.z * vec2(0.014, -0.006);
    float transmission = 1.0;
    for (int i = 0; i < count; ++i) {
        float opacity = mistPuffOpacity(camera, direction, distance, ubo.mistCenters[i], ubo.mistInverseRadii[i], drift);
        transmission *= 1.0 - opacity * ubo.floatingMist.y;
    }
    return (1.0 - transmission) * smoothstep(65.0, 120.0, distance);
}

AtmosphereSample tintedFog(vec3 tint, float opacity) {
    return AtmosphereSample(vec3(1.0 - opacity), tint * opacity);
}

AtmosphereSample sceneMistAt(vec3 direction, float distance) {
    vec3 camera = daylightWorldPosition(ubo.cameraPosition.xyz);
    return tintedFog(vec3(0.76, 0.84, 0.86), floatingMistOpacity(camera, direction, distance));
}

AtmosphereSample daylightAt(vec3 direction, float startDistance, float endDistance) {
    float cameraHeight = daylightWorldPosition(ubo.cameraPosition.xyz).y;
    float startHeight = cameraHeight + direction.y * startDistance;
    float upper = smoothstep(0.02, 0.48, direction.y);
    bool hasPreset = ubo.distanceFogParams.w > 0.0;
    vec3 horizonTint = hasPreset ? ubo.distanceFogHorizon.rgb : vec3(0.34, 0.51, 0.67);
    vec3 upperTint = hasPreset ? ubo.distanceFogUpper.rgb : vec3(0.24, 0.41, 0.60);
    float halfDistance = hasPreset ? ubo.distanceFogParams.y : 2700.0;
    return integrateAtmosphere(startHeight, direction, endDistance - startDistance,
        halfDistance, mix(horizonTint, upperTint, upper), normalize(ubo.sunLightDirection.xyz),
        ubo.sunLightColor.rgb * ubo.sunLightDirection.w);
}

AtmosphereSample distanceFogAt(vec3 direction, float distance, bool terrainFallback) {
    vec4 ranges = ubo.environmentFogRanges;
    if (ranges.y > 0.0) {
        float distanceOpacity = smoothstep(ranges.x, ranges.y, distance) * ubo.environmentFogColor.a;
        float surfaceHeight = daylightWorldPosition(ubo.cameraPosition.xyz).y + direction.y * distance;
        float lowland = 1.0 - smoothstep(ranges.z, ranges.w, surfaceHeight);
        float heightFade = smoothstep(ranges.x, mix(ranges.x, ranges.y, 0.4), distance);
        if (paintedTerrain()) {
            // The disc uses a radial mist rim. Here the falloff follows view
            // distance, with a moving lowland boundary fixed to the landscape.
            float reach = max(ranges.y - ranges.x, 1.0);
            float t = max(distance - ranges.x, 0.0) / reach;
            float nearHaze = 0.08 * smoothstep(0.0, 0.065, t);
            float air = 1.0 - (1.0 - nearHaze) * exp(-2.84 * pow(t, 1.12));
            float glow = pow(max(dot(direction, ubo.sunLightDirection.xyz), 0.0), 5.0);
            vec3 tint = vec3(0.30, 0.22, 0.10) * glow;
            float amount = air * ubo.environmentFogColor.a;
            vec3 haze = mix(vec3(0.34, 0.60, 0.72), ubo.environmentFogColor.rgb, smoothstep(0.04, 0.44, t));
            float valley = 0.0;
            if (t > 0.025 && surfaceHeight < ranges.w + 45.0) {
                vec2 xz = daylightWorldPosition(ubo.cameraPosition.xyz).xz + direction.xz * distance;
                float drift = ubo.time.w * 0.022;
                float roll = 0.65 * mistNoise(xz * 0.011 + drift) + 0.35 * mistNoise(xz * 0.031 - drift);
                valley = 1.0 - smoothstep(ranges.z, ranges.w, surfaceHeight + (roll - 0.5) * 90.0);
                valley *= smoothstep(0.025, 0.255, t) * ubo.environmentFogHeightColor.a;
            }
            return AtmosphereSample(vec3((1.0 - amount) * (1.0 - valley)),
                (haze + tint) * amount * (1.0 - valley) + (ubo.environmentFogHeightColor.rgb + tint) * valley);
        }
        // In the meadow, warm low air catches the light between successive
        // stands of trees. Keep the tops of the distant bluffs crisp.
        if (ubo.terrainStyle.x > 0.5) {
            float nearHaze = smoothstep(ranges.x, mix(ranges.x, ranges.y, 0.21), distance);
            float ground = 1.0 - smoothstep(ranges.z, mix(ranges.z,ranges.w,0.36), surfaceHeight);
            heightFade = mix(heightFade, nearHaze, ground * 0.46);
            distanceOpacity *= 0.76 + 0.24 * lowland;
        }
        float heightOpacity = lowland * heightFade * ubo.environmentFogHeightColor.a;
        float distanceTransmission = 1.0 - distanceOpacity;
        // Distant air veils the lowland tint as well as the lit surface.
        return AtmosphereSample(vec3(distanceTransmission * (1.0 - heightOpacity)),
            ubo.environmentFogColor.rgb * distanceOpacity +
            ubo.environmentFogHeightColor.rgb * (heightOpacity * distanceTransmission));
    }
    if (terrainFallback && ubo.distanceFogParams.w == 0.0) {
        // 旧场景缺少雾预设时沿用地形薄雾。
        float haze = 1.0 - exp2(-max(distance - 125.0, 0.0) / 1350.0);
        haze *= mix(0.58, 0.34, smoothstep(0.02, 0.48, direction.y));
        return tintedFog(vec3(0.19, 0.34, 0.48), haze);
    }
    float startDistance = ubo.distanceFogParams.x;
    float fogDistance = distance - startDistance;
    float strength = ubo.distanceFogParams.z;
    if (fogDistance <= 0.0 || strength <= 0.0) return tintedFog(vec3(0.0), 0.0);

    if (ubo.daylight.x > 0.0) {
        AtmosphereSample air = daylightAt(direction, startDistance, distance);
        return AtmosphereSample(mix(vec3(1.0), air.transmittance, strength), air.inscatter * strength);
    }

    float upper = smoothstep(0.02, 0.48, direction.y);
    vec3 tint = mix(ubo.distanceFogHorizon.rgb, ubo.distanceFogUpper.rgb, upper);
    float opticalDepth = (fogDistance / ubo.distanceFogParams.y) * mix(1.0, 0.65, upper);
    return tintedFog(tint, (1.0 - exp2(-opticalDepth)) * strength);
}

AtmosphereSample sceneFogAt(vec3 position, bool terrainFallback) {
    // 用相机到表面的欧氏距离作为积分上限，单位为米。
    vec3 ray = position - ubo.cameraPosition.xyz;
    float normalizedDistance = length(ray);
    if (normalizedDistance <= 0.0) return tintedFog(vec3(0.0), 0.0);
    float distance = normalizedDistance / max(ubo.cameraPosition.w, 1e-8);
    vec3 direction = ray / normalizedDistance;
    AtmosphereSample haze = distanceFogAt(direction, distance, terrainFallback);
    AtmosphereSample mist = sceneMistAt(direction, distance);

    // 浮雾覆盖在大气透视前面。逐通道合成透射率和入散射。
    return AtmosphereSample(haze.transmittance * mist.transmittance,
        haze.inscatter * mist.transmittance + mist.inscatter);
}

AtmosphereSample sceneFogAt(vec3 position) {
    return sceneFogAt(position, false);
}

vec3 applySceneFog(vec3 color, AtmosphereSample fog) {
    return color * fog.transmittance + fog.inscatter;
}
