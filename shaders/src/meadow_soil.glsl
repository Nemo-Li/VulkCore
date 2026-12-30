// Adapted from anime-meadow's land and soil shaders (Andrew DiZenzo, MIT,
// assets/anime_meadow/LICENSE.txt). Distances and pixel footprints are in metres.
float detailWeight(float size, float pixel) {
    return 1.0 - smoothstep(0.35, 1.10, pixel / size);
}

const vec2 groundSun = vec2(-0.845, 0.535);

mat2 groundRotation(float a) {
    float c = cos(a), s = sin(a);
    return mat2(c, s, -s, c);
}

float pebbleOutline(vec2 p, mat2 turn, float slim) {
    vec2 q = (turn * p) * vec2(1.0, slim);
    vec2 a = abs(q);
    float radius = pow(dot(a, a * a) + 0.000001, 0.33333);
    return max(radius, abs(dot(q, vec2(0.62, 0.79))) * 1.02);
}

// Draw a chipped stone and its short shadow in the same rotated grid.
vec3 pebbles(vec3 c, vec2 p, float scale, vec2 direction, float seed,
             float density, vec2 radii, float fleck, float amount) {
    if (amount <= 0.0) return c;
    mat2 grid = mat2(direction, vec2(-direction.y, direction.x));
    vec2 q = grid * p * scale;
    float h = hash1(floor(q) + vec2(seed, seed * 1.7));
    if (h > density) return c;
    vec2 offset = hash2(floor(q) + vec2(seed + 3.0, seed));
    vec2 sun = grid * groundSun;
    float r = scale * mix(radii.x, radii.y, fract(h * 57.3));
    vec2 o = (fract(q) - 0.5 - (offset - 0.5) * (1.0 - 3.0 * r)) / r;
    mat2 turn = groundRotation(-h * 913.0);
    float slim = 1.15 + 0.5 * offset.y;
    float d = pebbleOutline(o, turn, slim);
    float side = clamp(0.5 + 0.62 * dot(o, sun) * min(1.0, d), 0.0, 1.0);
    float shade = (1.0 - smoothstep(0.75, 1.35, pebbleOutline(o + sun * 0.42, turn, slim)))
                * smoothstep(0.8, 1.0, d);
    c *= mix(vec3(1.0), vec3(0.60, 0.55, 0.52), shade * 0.75 * amount);
    vec3 body = offset.x > 0.75 ? vec3(0.47, 0.50, 0.50) :
        mix(vec3(0.56, 0.535, 0.47), vec3(0.70, 0.59, 0.40), offset.x);
    body *= mix(vec3(0.62, 0.62, 0.70), vec3(1.22, 1.17, 1.05),
                smoothstep(0.22, 0.80, side + (fleck - 0.5) * 0.15));
    return mix(c, body, (1.0 - smoothstep(0.84, 1.0, d)) * amount);
}

vec3 sandPaint(vec3 c, vec2 p, float trailOffset, float edge, float border, float fleck, float grain, float near, float pixel) {
    if (near <= 0.0) return c;
    vec3 original = c;
    float wear = noise2(p * 0.75 + vec2(80.0, 3.0)) * 0.7 + fleck * 0.3 + grain * 0.13;
    c = mix(c, vec3(0.900, 0.785, 0.480), 0.42 * smoothstep(0.535, 0.580, wear));
    c *= mix(vec3(1.0), vec3(0.80, 0.77, 0.74), 0.55 * (1.0 - smoothstep(0.325, 0.380, wear)));

    float offset = abs(trailOffset + (noise2(vec2(p.y * 0.6, 7.0)) - 0.5) * 0.35);
    float rut = noise2(vec2(p.y * 0.33 + 9.0, p.x * 0.2)) + (fleck - 0.5) * 0.3;
    float a = (offset - 0.46) / 0.11, b = (offset - 0.68) / 0.07;
    c *= mix(vec3(1.0), vec3(0.80, 0.77, 0.72), 0.75 * exp(-a * a) * smoothstep(0.25, 0.55, rut));
    c *= 1.0 + 0.08 * exp(-b * b) * smoothstep(0.35, 0.60, rut);
    c *= 1.0 + (noise2(p * 31.0) - 0.5) * 0.13 * detailWeight(0.032, pixel) + grain * 0.10;

    float drift = 0.10 + 0.75 * smoothstep(0.42, 0.72, noise2(p * 0.38 + 50.0))
                       + 0.35 * (1.0 - smoothstep(0.60, 0.80, edge));
    c = pebbles(c, p, 13.0, vec2(0.0044, -1.0), 11.0, 0.42 * drift,
                vec2(0.006, 0.014), fleck, 0.65 * detailWeight(0.022, pixel));
    c = pebbles(c, p, 5.2, vec2(-0.5328, -0.8462), 23.0, 0.40 * drift,
                vec2(0.014, 0.034), fleck, 0.90 * detailWeight(0.054, pixel));
    c = pebbles(c, p, 1.9, vec2(0.7654, -0.6435), 37.0, 0.24 * drift,
                vec2(0.038, 0.080), fleck, detailWeight(0.128, pixel));
    c *= mix(vec3(1.0), vec3(0.66, 0.70, 0.52), 0.70 * (1.0 - smoothstep(0.53, 0.60, border)));
    return mix(original, c, near);
}

vec3 turfPaint(vec3 c, vec2 p, float rim, float fleck, float grain, float near) {
    float clover = noise2(p * 0.30 + vec2(70.0, 12.0)) * 0.62
                 + noise2(p * 0.95 + vec2(5.0, 31.0)) * 0.38 + (fleck - 0.5) * 0.10 * near;
    c *= mix(vec3(1.0), vec3(0.62, 0.80, 1.05), 0.75 * smoothstep(0.54, 0.60, clover));
    c *= mix(vec3(1.0), vec3(1.22, 1.10, 0.90), 0.55 * (1.0 - smoothstep(0.33, 0.40, clover)));
    if (near < 1.0) {
        float broad = noise2(p * 0.075 + 31.0) * 0.6 + noise2(p * vec2(0.17, 0.21) + 9.0) * 0.4;
        c *= mix(vec3(1.0), vec3(0.66, 0.84, 1.00), 0.60 * (1.0 - near) * smoothstep(0.53, 0.59, broad));
        c *= mix(vec3(1.0), vec3(1.20, 1.10, 0.92), 0.50 * (1.0 - near) * (1.0 - smoothstep(0.38, 0.45, broad)));
    }
    return c * (1.0 + grain * 0.34) * mix(vec3(1.0), vec3(0.72, 0.84, 0.80), rim * 0.8);
}

vec3 petals(vec3 c, vec2 p, float edge, float amount) {
    if (amount <= 0.0) return c;
    vec2 q = p * 3.1, cell = floor(q);
    float h = hash1(cell + vec2(7.0, 91.0));
    if (h > 0.02 + 0.30 * (1.0 - smoothstep(0.60, 0.95, edge))) return c;
    vec2 jitter = hash2(cell + vec2(17.0, 5.0));
    vec2 o = groundRotation(-h * 431.0) * (fract(q) - 0.25 - 0.5 * jitter) / (3.1 * (0.017 + 0.012 * jitter.y));
    float d = max(abs(o.x), abs(o.y) / (0.62 * sqrt(max(0.02, 1.0 - o.x * o.x))));
    vec3 petal = jitter.x > 0.95 ? vec3(0.44, 0.60, 0.88) :
                 jitter.x > 0.68 ? vec3(0.95, 0.70, 0.18) : vec3(0.93, 0.90, 0.80);
    return mix(c, petal * (0.86 + 0.20 * jitter.y), (1.0 - smoothstep(0.8, 1.0, d)) * amount);
}

// Broad stones lie in occasional drifts. Their rim catches the sun on one
// side and falls into shade on the other.
vec3 stoneSlabs(vec3 c, vec2 p, vec2 brush, float soil, float dab, float fleck, float fine, float near) {
    if (near <= 0.0 || soil <= 0.38) return c;
    vec2 cell = floor(p * 0.85);
    float threshold = 0.93 - 0.34 * smoothstep(0.55, 0.75, noise2(p * 0.16 + 50.0));
    if (hash1(cell + 7.0) < threshold) return c;
    vec2 o = fract(p * 0.85) - 0.25 - hash2(cell) * 0.5;
    vec2 q = groundRotation(hash1(cell + 5.0) * 3.1416) * o;
    float size = 0.10 + 0.13 * hash1(cell + 19.0);
    float d = pow(pow(abs(q.x), 2.6) + pow(abs(q.y) * 1.6, 2.6), 0.385)
            + (fleck - 0.5) * 0.05 - size + 0.18;
    float rim = smoothstep(0.075, 0.165, d + (fleck - 0.5) * 0.03)
              * dot(o / max(length(o), 0.001), groundSun);
    vec3 stone = vec3(0.60, 0.62, 0.50) * (0.86 + 0.28 * dab) * (1.0 + (fine - 0.5) * 0.16);
    stone *= 1.0 - 0.24 * smoothstep(0.62, 0.74, noise2(brush * vec2(3.2, 9.0) + 60.0));
    stone = mix(stone, rim > 0.0 ? vec3(0.83, 0.80, 0.64) : stone * vec3(0.52, 0.55, 0.64),
                min(1.0, abs(rim)) * 0.85);
    float amount = near * smoothstep(0.38, 0.52, soil);
    float mask = amount * (1.0 - smoothstep(0.168, 0.19, d));
    return mix(c, stone, mask) * (1.0 - 0.28 * amount * (1.0 - smoothstep(0.19, 0.24, d)) * (1.0 - mask));
}

// The meadow supplies its hand-painted cover. Tiled terrain derives the same
// channel from the distance to the nearest trail edge, including junctions.
vec3 meadowGroundPaint(vec2 p, vec2 cover, float offset, float near, float pixel) {
    // Two fixed orientations of the brush alternate in patches.
    vec2 a = mat2(0.94, 0.34, -0.34, 0.94) * p;
    vec2 b = mat2(0.42, -0.91, 0.91, 0.42) * p;
    float lay = smoothstep(0.40, 0.60, noise2(p * 0.42 + 21.0));
    float dab = mix(noise2(a * vec2(0.9, 2.3)), noise2(b * vec2(0.9, 2.1) + 7.0), lay);
    float fleck = mix(noise2(a * vec2(3.0, 7.0) + 11.0), noise2(b * vec2(2.8, 6.4) + 3.0), lay);
    float wide = noise2(p * 0.55 + 4.0);
    float fine = noise2(p * 9.0 + vec2(a.x * 3.0, 0.0));
    float grain = (fine - 0.5) * detailWeight(0.10, pixel);
    float edge = cover.x + (wide - 0.5) * 0.20 + (dab - 0.5) * 0.26 + (fleck - 0.5) * 0.20 * near;
    float islet = noise2(p * 1.9 + vec2(61.0, 17.0)) + (fleck - 0.5) * 0.22;
    float border = edge + grain * 0.10 - 0.24 * smoothstep(0.66, 0.80, islet) * (1.0 - smoothstep(0.62, 0.86, edge));
    float soil = smoothstep(0.500, 0.545, border);

    vec3 turf = vec3(0.0), earth = vec3(0.0);
    if (soil < 1.0) {
        turf = greenAt(p, cover.y + (dab - 0.5) * 0.30 * near + (wide - 0.5) * 0.22);
        turf *= 0.90 + 0.20 * fleck * near;
        turf = turfPaint(turf, p, smoothstep(0.44, 0.505, border) * (1.0 - soil), fleck, grain, near);
    }
    if (soil > 0.0) {
        earth = mix(vec3(0.7011, 0.5457, 0.2462), vec3(0.8388, 0.7011, 0.3613),
                    smoothstep(0.22, 0.68, (wide + dab) * 0.5));
        earth = mix(earth, vec3(0.8963, 0.7991, 0.4910), smoothstep(0.60, 0.85, fleck) * 0.40 * near);
        earth *= 1.0 - 0.13 * smoothstep(0.64, 0.80, noise2(b * vec2(1.6, 2.6) + 40.0)) * near;
        earth = mix(earth, vec3(0.42, 0.48, 0.13), (1.0 - smoothstep(0.58, 0.71, edge)) * 0.30);
        earth = sandPaint(earth, p, offset, edge, border, fleck, grain, near, pixel);
    }
    vec3 paint = petals(mix(turf, earth, soil), p, edge, near * detailWeight(0.05, pixel));
    paint = stoneSlabs(paint, p, b, cover.x, dab, fleck, fine, near);
    return paint;
}
