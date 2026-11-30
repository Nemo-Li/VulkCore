// 晴天空气的单次散射近似。天空和场景表面沿同一个密度模型积分。
struct AtmosphereSample {
    vec3 transmittance;
    vec3 inscatter;
};
// Rayleigh 相函数的 1 + cos²θ 给出前后对称的角度分布。颜色权重在下方单独控制。
float rayleighPhase(float cosine) {
    return 0.75 * (1.0 + cosine * cosine);
}

float miePhase(float cosine, float anisotropy) {
    // Henyey–Greenstein 前向散射。正的各向异性系数将能量集中到太阳附近，归一化使正对太阳时为 1。
    float forward = 1.0 - anisotropy;
    return pow((forward * forward) /
        max(1.0 + anisotropy * anisotropy - 2.0 * anisotropy * cosine, 1e-4), 1.5);
}

// 沿直线积分两种指数密度。负海拔的密度取海平面值，水平射线取解析式的极限。
vec2 atmosphereColumnDensity(float startHeight, float endHeight, float distance) {
    const vec2 scaleHeights = vec2(3600.0, 820.0); // 空气分子、气溶胶，单位为米
    float lowerHeight = min(startHeight, endHeight);
    float upperHeight = max(startHeight, endHeight);
    float belowSea = clamp(-lowerHeight / max(upperHeight - lowerHeight, 1e-4), 0.0, 1.0);
    vec2 span = (max(upperHeight, 0.0) - max(lowerHeight, 0.0)) / scaleHeights;
    vec2 mean = (1.0 - exp(-span)) / max(span, vec2(1e-4));
    mean = mix(1.0 - 0.5 * span, mean, step(vec2(1e-3), span));
    vec2 density = exp(-max(lowerHeight, 0.0) / scaleHeights) * mean;
    return distance * mix(density, vec2(1.0), belowSea);
}

AtmosphereSample integrateAtmosphere(float startHeight, vec3 direction, float distance,
    float halfDistance, vec3 airlightTint, vec3 sunDirection, vec3 sunlight) {
    float endHeight = startHeight + direction.y * distance;
    vec2 column = atmosphereColumnDensity(startHeight, endHeight, distance) / max(halfDistance, 1.0);
    // 海平面水平视线上的绿色通道以 halfDistance 为半衰距离。
    vec3 molecularDepth = vec3(0.25, 0.60, 1.10) * column.x;
    float aerosolDepth = 0.40 * column.y;
    vec3 opticalDepth = molecularDepth + aerosolDepth;
    vec3 transmittance = exp2(-opticalDepth);

    float cosine = clamp(dot(direction, sunDirection), -1.0, 1.0);
    vec3 molecularLight = airlightTint * (0.87 * rayleighPhase(cosine));
    vec3 aerosolLight = airlightTint * vec3(1.13, 1.02, 0.86) *
        (0.78 + 0.55 * miePhase(cosine, 0.78));
    // 用两种介质的光学厚度估算整段视线的入散射源项。
    vec3 source = (molecularDepth * molecularLight + aerosolDepth * aerosolLight) /
        max(opticalDepth, vec3(1e-5));
    float sunVisibility = smoothstep(-0.10, 0.05, sunDirection.y);
    float exposure = max(1.0, max(sunlight.r, max(sunlight.g, sunlight.b)));
    vec3 inscatter = (1.0 - transmittance) * source * (sunlight / exposure) * sunVisibility;
    return AtmosphereSample(transmittance, inscatter);
}
