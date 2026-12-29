// Calibrated to the sunlit BOTW Hyrule Field reference: layered spring green with warm sunlit
// crests, rich cool jade shaded sides, and luminous near-to-far pastel meadow progression.
const vec3 kMeadowAmbientGain = vec3(6.60, 3.65, 14.50);
const vec3 kMeadowSunGain = vec3(15.20, 7.25, 24.50);

vec3 meadowAlbedo(vec3 linearTint) {
    // The source includes very dark tints for healthy grass. Narrow their luminance
    // range around #183408 while preserving hue and letting black stay black.
    const float referenceLuminance = 0.02668;
    float luminance = dot(linearTint, vec3(0.2126, 0.7152, 0.0722));
    return linearTint * pow(max(luminance / referenceLuminance, 0.10), -0.86);
}

float meadowDiffuse(float facing) {
    float ramp = smoothstep(-0.30, 0.86, facing);
    // Expressive BOTW painterly cel-ramp separating sunlit and shaded grass hemispheres clearly.
    float painted = mix(ramp, smoothstep(0.14, 0.72, ramp), 0.38);
    return mix(0.24, 0.96, painted);
}

float meadowHash21(vec2 p) {
    uvec2 q = uvec2(ivec2(floor(p)));
    uint h = (q.x * 0x9E3779B9u) ^ (q.y * 0x85EBCA6Bu) ^ 0x27D4EB2Du;
    h = (h ^ (h >> 15u)) * 0x85EBCA6Bu;
    h = (h ^ (h >> 13u)) * 0xC2B2AE35u;
    h ^= h >> 16u;
    return float(h & 0x00FFFFFFu) * (1.0 / 16777216.0);
}

float meadowValueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = meadowHash21(i);
    float b = meadowHash21(i + vec2(1.0, 0.0));
    float c = meadowHash21(i + vec2(0.0, 1.0));
    float d = meadowHash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

// The generated field has no diffuse atlas. Paint the same patches across
// the short turf, individual blades and the silhouettes on distant cards.
vec3 meadowPasture(vec2 p) {
    float wash = meadowValueNoise(p * 0.13 + vec2(7.2, 3.4));
    float streak = meadowValueNoise(p * vec2(0.47, 0.84) + wash);
    float warm = smoothstep(0.21, 0.79, wash * 0.60 + streak * 0.40);
    return mix(vec3(0.131, 0.312, 0.061), vec3(0.341, 0.501, 0.105), warm);
}

// Low-frequency two-octave painterly meadow color patches (~26m and ~64m wavelengths)
// shared across LOD0, LOD1, and ground canopy for seamless Ghibli hillside color variation.
vec3 meadowMacroTint(vec2 worldXZ) {
    const mat2 rot = mat2(0.80, -0.60, 0.60, 0.80);
    float n1 = meadowValueNoise(worldXZ / 18.0);
    float n2 = meadowValueNoise((rot * worldXZ) / 48.0 + vec2(13.7, -9.2));
    float patchField = clamp(n1 * 0.56 + n2 * 0.44, 0.0, 1.0);
    vec3 deepCool = vec3(0.85, 0.97, 1.09);
    vec3 lushMid = vec3(0.99, 1.01, 0.98);
    vec3 warmGold = vec3(1.13, 1.05, 0.85);
    float lowT = smoothstep(0.18, 0.52, patchField);
    float highT = smoothstep(0.48, 0.84, patchField);
    return mix(mix(deepCool, lushMid, lowT), warmGold, highT);
}

// Anisotropic watercolor brushwork for the ground grass cover along the wind/grass flow axis.
vec3 meadowGroundBrushwork(vec2 worldXZ, float farBlend) {
    const vec2 flow = vec2(0.82, 0.57);
    const vec2 crossFlow = vec2(-0.57, 0.82);
    vec2 aligned = vec2(dot(worldXZ, flow), dot(worldXZ, crossFlow));
    float mediumStroke = meadowValueNoise(aligned * vec2(1.0 / 3.6, 1.0 / 2.0) + vec2(4.2, -7.1));
    float fineStroke = meadowValueNoise(aligned * vec2(1.0 / 1.05, 1.0 / 0.48) + vec2(-11.3, 3.8));
    float fineWeight = 1.0 - smoothstep(0.05, 0.65, farBlend);
    float brush = mix(mediumStroke, mediumStroke * 0.62 + fineStroke * 0.38, fineWeight);
    float contrast = mix(0.88, 0.52, clamp(farBlend, 0.0, 1.0));
    float signedBrush = (brush - 0.5) * 2.0 * contrast;
    return mix(vec3(0.88, 0.95, 1.04), vec3(1.11, 1.06, 0.92), 0.5 + 0.5 * signedBrush);
}

vec3 meadowLighting(vec3 ambient, vec3 directSun, vec3 pointLight, float sunVis, float contactShadow) {
    // Shift ambient sky fill gently toward clear cool cyan-teal inside cast and cloud
    // shadows while keeping sunlit regions clean and vibrant.
    float shade = 1.0 - clamp(sunVis, 0.0, 1.0);
    // Cool jade-cyan sky fill in shaded regions vs crisp warm spring sunlit highlight.
    vec3 coolShadowTint = mix(vec3(0.94, 1.00, 1.06), vec3(0.62, 0.98, 1.40), shade);
    vec3 contactTint = mix(vec3(1.0), vec3(0.64, 0.76, 0.80), clamp(contactShadow, 0.0, 1.0));
    vec3 sunTint = vec3(1.02, 1.00, 0.96);
    return ambient * kMeadowAmbientGain * coolShadowTint * contactTint +
        directSun * kMeadowSunGain * sunTint + pointLight;
}

vec3 meadowLighting(vec3 ambient, vec3 directSun, vec3 pointLight, float sunVis) {
    return meadowLighting(ambient, directSun, pointLight, sunVis, 0.0);
}

vec3 meadowLighting(vec3 ambient, vec3 directSun, vec3 pointLight) {
    return meadowLighting(ambient, directSun, pointLight, 1.0, 0.0);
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
    // Deeper cool-emerald wind troughs vs warm luminous pale-chartreuse sunlit gust crests.
    vec3 waveTint = mix(vec3(0.88, 0.95, 1.05), vec3(1.16, 1.11, 1.02), clamp(windGust, 0.0, 1.0));
    return mix(vec3(1.0), waveTint, mask);
}

// Authentic BOTW near-to-far meadow depth progression:
// vibrant layered spring green near -> soft pastel mid -> luminous pale cream-mint far meadow
// while preserving cool sage-teal shading on back-lit / shadowed distant slopes.
vec3 meadowPastelLift(vec3 color, float worldDistance, float sunVis) {
    float midLift = smoothstep(8.0, 44.0, worldDistance) * 0.30;
    float farLift = smoothstep(32.0, 115.0, worldDistance) * 0.38;
    float totalLift = clamp(midLift + farLift, 0.0, 0.64);
    vec3 sunlitPastel = vec3(0.50, 0.72, 0.34);
    vec3 shadedPastel = vec3(0.24, 0.46, 0.44);
    vec3 target = mix(shadedPastel, sunlitPastel, clamp(sunVis, 0.0, 1.0));
    return mix(color, target, totalLift);
}
