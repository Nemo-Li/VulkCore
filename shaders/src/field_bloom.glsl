vec2 flowerLean(vec2 at, float seed, vec4 form, float ground, float time) {
    float roll = noise2(at * 0.085 - vec2(time * 0.62, time * 0.24)), gust = smoothstep(0.42, 0.86, roll);
    vec2 lean = vec2(0.86, 0.34) * (0.08 + gust * 0.50) + vec2(sin(time * 2.3 + at.x * 1.3 + seed * 6.0), cos(time * 2.0 + at.y * 1.5 + seed * 5.0)) * (0.05 + 0.06 * gust);
    vec3 player = paintedTerrain() ? daylightWorldPosition(ubo.playerPosition.xyz) : walker();
    if (paintedTerrain()) player.y -= ground;
    vec2 off = at - player.xz; float d = length(off);
    lean += off / max(d, 0.05) * descending(0.95, 0.10, d) * 1.3 * descending(0.7, 0.2, player.y) * (paintedTerrain() ? ubo.playerPosition.w : 1.0);

    // Each stem has a lean of its own.
    lean += vec2(cos(form.z), sin(form.z)) * (0.06 + 0.16 * fract(seed * 7.7));
    float b = length(lean); lean *= min(1.0, 1.2 / max(b, 0.01));
    return lean;
}

/** False where no flower grows. `lean` is how far the head is pushed, per metre of stem. */
bool stand(vec4 root, vec4 form, vec3 ground, float time, out vec3 base, out vec2 lean, out float high, out vec3 cov) {
    vec2 at = root.xy; float seed = root.z;
    base = vec3(at.x, 0.0, at.y); lean = vec2(0.0); high = 0.0;
    if (paintedTerrain()) {
        base.y = ground.x - 0.01;
        float growth = fieldNoise(at * 0.33 + 12.0);
        float turf = 1.36 * ground.y * ubo.terrainStyle.y *
            mix(0.55, 1.06, smoothstep(0.21, 0.69, growth)) * mix(0.35, 1.0, ground.z);
        high = turf * (1.08 + 0.24 * fract(seed * 3.3)) + form.x;
        cov = vec3(0, growth, ground.y);
        lean = flowerLean(at, seed, form, base.y, time);
        return true;
    }
    cov = coverAt(at);
    float grows = descending(0.43, 0.37, cov.x + (fract(seed * 9.1) - 0.5) * 0.05);
    if (grows < 0.05) return false;
    float turf = 0.62 * (0.30 + 0.62 * cov.z) * descending(0.55, 0.34, cov.x);
    high = (turf * (1.08 + 0.24 * fract(seed * 3.3)) + form.x) * grows;
    base.y = elevation(at) - 0.01;
    lean = flowerLean(at, seed, form, base.y, time);
    return true;
}
/** A point on the stem: t is 0 at the root and 1 at the head. */
vec3 stemAt(vec3 base, vec2 lean, float high, float t) {
    return base + vec3(lean.x, 0.0, lean.y) * t * t * high + vec3(0.0, t * high * (1.0 - 0.36 * dot(lean, lean) * t), 0.0);
}
/** Flowers look toward the sun, each a little its own way, and nod with the wind. */
vec3 faceAt(vec4 root, vec4 form, vec2 lean) {
    float a = form.z * 3.0 + root.z * 9.0;
    return normalize(vec3(0.0, 0.62, 0.0) + uSun * 0.85 + vec3(cos(a), 0.0, sin(a)) * (0.20 + 0.45 * fract(root.z * 3.7)) + vec3(lean.x, 0.0, lean.y) * 0.45);
}
