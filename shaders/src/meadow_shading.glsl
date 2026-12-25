// Fitted to shaded #465E31 and sunlit #98C063 from the BOTW reference.
// The gains act on scene lights in linear space, with direct light added after visibility.
const vec3 kMeadowAmbientGain = vec3(8.254, 3.897, 11.726);
const vec3 kMeadowSunGain = vec3(17.818, 8.555, 24.398);

vec3 meadowAlbedo(vec3 linearTint) {
    // The source includes very dark tints for healthy grass. Narrow their luminance
    // range around #183408 while preserving hue and letting black stay black.
    const float referenceLuminance = 0.02668;
    float luminance = dot(linearTint, vec3(0.2126, 0.7152, 0.0722));
    return linearTint * pow(max(luminance / referenceLuminance, 0.10), -0.86);
}

float meadowDiffuse(float facing) {
    return mix(0.25, 0.84, smoothstep(-0.24, 0.82, facing));
}

vec3 meadowLighting(vec3 ambient, vec3 directSun, vec3 pointLight, float sunVis) {
    // Shift ambient sky fill gently toward clear cool cyan-teal inside cast and cloud
    // shadows while keeping sunlit regions clean and vibrant.
    float shade = 1.0 - clamp(sunVis, 0.0, 1.0);
    vec3 coolShadowTint = mix(vec3(1.0), vec3(0.72, 1.03, 1.40), shade);
    return ambient * kMeadowAmbientGain * coolShadowTint + directSun * kMeadowSunGain + pointLight;
}

vec3 meadowLighting(vec3 ambient, vec3 directSun, vec3 pointLight) {
    return meadowLighting(ambient, directSun, pointLight, 1.0);
}

// Organic 2D rolling wind gust field (wavelength ~22-36 m) shared across LOD0, LOD1,
// and distant terrain grass cover so wind waves sweep seamlessly up the hillsides.
float meadowWindGust(vec2 worldXZ, float time) {
    const vec2 windDir = vec2(0.82, 0.57);
    const vec2 windCross = vec2(-0.57, 0.82);
    float along = dot(worldXZ, windDir);
    float across = dot(worldXZ, windCross);
    float frontWarp = sin(across * 0.085 + along * 0.035 - time * 0.28) * 3.8
        + cos(across * 0.14 - along * 0.045 + time * 0.21) * 1.9;
    float wave1 = sin((along + frontWarp) * 0.21 - time * 1.35);
    float oblique = dot(worldXZ, vec2(0.51, 0.86));
    float wave2 = sin((oblique - frontWarp * 0.45) * 0.26 - time * 1.12 + 1.4);
    float patchMod = 0.5 + 0.5 * sin(across * 0.11 - along * 0.05 + time * 0.35);
    float raw = wave1 * 0.58 + wave2 * 0.30 + (patchMod - 0.5) * 0.24;
    return smoothstep(-0.10, 0.65, raw);
}

vec3 meadowWindWaveTint(float windGust, float heightFactor, float sunVis) {
    float mask = clamp(heightFactor * sunVis, 0.0, 1.0);
    // Deeper cool-emerald wind troughs vs warm golden-chartreuse sunlit gust crests.
    vec3 waveTint = mix(vec3(0.86, 0.92, 1.01), vec3(1.38, 1.24, 0.84), clamp(windGust, 0.0, 1.0));
    return mix(vec3(1.0), waveTint, mask);
}
