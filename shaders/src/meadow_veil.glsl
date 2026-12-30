// Depth-based light shafts and colour treatment from anime-meadow's
// atmosphere.ts and screen.ts. Only the landscape receives drifting shade.
#include "meadow_air.glsl"

layout(binding = 3) uniform sampler2D sceneDepth;

float crownShade(vec3 p, float under, int crowns) {
    float shade = 0.0;
    while (crowns != 0) {
        int i = findLSB(crowns);
        crowns &= crowns - 1;
        vec4 crown = ubo.meadowCrowns[i];
        if (crown.w <= 0.0) continue;
        vec3 delta = crown.xyz - p;
        float along = dot(delta, uSun);
        float across = sqrt(max(0.0, dot(delta, delta) - along * along));
        float edge = descending(crown.w * 1.04, crown.w * 0.70, across);
        // Tiled terrain has no fixed clearing plane. Bound the shaft below
        // each crown and fade it out before that tree leaves the nearby set.
        if (paintedTerrain()) {
            edge *= descending(3.8, 2.4, delta.y / crown.w);
            edge *= descending(62.0, 38.0, distance(daylightWorldPosition(ubo.cameraPosition.xyz), crown.xyz));
        }
        shade = max(shade, edge * smoothstep(crown.w * under * 0.45, crown.w * under * 0.95 + 0.001, along));
    }
    return shade;
}

vec2 sunPlane(vec3 p) {
    return p.xz - uSun.xz / max(uSun.y, 0.001) * p.y;
}

float fieldShade(vec3 at) {
    vec2 drift = vec2(-810.8, -853.1) - vec2(2.8, 1.1) * ubo.time.w;
    vec2 q = (sunPlane(at) + drift) * 0.0165;
    q += (noise2(q * 1.7 + 3.1) - 0.5) * 0.5;
    return smoothstep(0.40, 0.68, noise2(q) * 0.66 + noise2(q * 2.6 + 5.0) * 0.25
                                  + noise2(q * 6.3 + 1.0) * 0.09);
}

float shaftLight(vec3 eye, vec3 way, float end) {
    if (paintedTerrain() && ubo.meadowCrowns[0].w <= 0.0) return 0.0;
    if (end <= 2.5 || way.y >= 0.21 || (!paintedTerrain() && length(eye.xz) > end + 39.0)) return 0.0;
    // A crown projects a cylinder along the light. Clip the integration
    // interval to the crossed cylinders so the 22 samples resolve fine rays
    // even when the terrain is far away. Reject empty pixels before marching.
    vec3 across = way - uSun * dot(way, uSun);
    float invLength2 = 1.0 / max(dot(across, across), 0.000001);
    float first = end, last = 2.5;
    int crowns = 0;
    for (int i = 0; i < 8; ++i) {
        vec4 crown = ubo.meadowCrowns[i];
        if (crown.w <= 0.0) continue;
        vec3 delta = crown.xyz - eye;
        delta -= uSun * dot(delta, uSun);
        float mid = dot(delta, across) * invLength2;
        vec3 offset = delta - across * mid;
        float radius = 1.04 * crown.w;
        float chord2 = radius * radius - dot(offset, offset);
        if (chord2 <= 0.0) continue;
        float halfChord = sqrt(chord2 * invLength2);
        float lo = max(2.5, mid - halfChord), hi = min(end, mid + halfChord);
        if (lo >= hi) continue;
        first = min(first, lo);
        last = max(last, hi);
        crowns |= 1 << i;
    }
    if (crowns == 0) return 0.0;
    const int steps = 22;
    float spacing = (last - first) / float(steps);
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    float sum = 0.0;
    for (int i = 0; i < steps; ++i) {
        vec3 p = eye + way * (first + (float(i) + mix(0.5, jitter, 0.18)) * spacing);
        if (!paintedTerrain() && (p.y < -0.2 || p.y > 6.5)) continue;
        float shade = crownShade(p, 1.0, crowns);
        if (shade <= 0.0) continue;
        float beam = noise2(sunPlane(p) * 0.52 + vec2(3.0 + 0.05 * ubo.time.w, 8.0));
        float falloff = paintedTerrain() ? 0.60 : smoothstep(-0.2, 0.8, p.y) * descending(6.5, 3.5, p.y);
        sum += shade * smoothstep(0.52, 0.70, beam) * falloff;
    }
    return (1.0 - exp(-sum * spacing * 0.11)) * descending(0.21, 0.10, way.y);
}

vec3 fieldAtmosphere(vec3 c, vec2 uv) {
    float depth = texelFetch(sceneDepth, ivec2(gl_FragCoord.xy), 0).r;
    // Invert Vulkan's [0,1] perspective depth and the scene's uniform scale.
    vec3 ray = transpose(mat3(ubo.view)) * vec3((uv * 2.0 - 1.0) /
        vec2(ubo.projection[0][0], ubo.projection[1][1]), -1.0);
    vec3 way = normalize(ray);
    vec3 eye = daylightWorldPosition(ubo.cameraPosition.xyz) - (paintedTerrain() ? vec3(0.0) : fieldOrigin);
    float z = ubo.projection[3][2] / (depth + ubo.projection[2][2]) / ubo.cameraPosition.w;
    float d = z * length(ray);
    float toward = max(0.0, dot(way, uSun));
    bool sky = depth >= 1.0;
    if (!sky) {
        vec3 at = eye + ray * z;
        const vec3 luma = vec3(0.30, 0.59, 0.11);
        float light = dot(c, luma);
        vec3 rich = c * clamp(pow(max(light, 0.002) / 0.34, 0.26), 0.55, 1.18);
        float top = max(rich.r, max(rich.g, rich.b)) + 0.0001;
        float green = smoothstep(0.02, 0.22, (rich.g - rich.r) / top) *
                      smoothstep(0.55, 0.90, 1.0 - min(rich.r, min(rich.g, rich.b)) / top);
        rich = mix(vec3(dot(rich, luma)), rich, 0.96 - 0.12 * green) *
            mix(vec3(0.90, 1.0, 1.14), vec3(1.05, 1.0, 0.95), smoothstep(0.05, 0.42, light));
        c = mix(c, rich, 1.0 - 0.5 * smoothstep(60.0, 320.0, d));
        float shade = fieldShade(at) * mix(0.45, 1.0, smoothstep(0.03, 0.22, light));
        float farShade = paintedTerrain() ? 0.10 : 0.72;
        c *= mix(vec3(1.0), vec3(0.36, 0.51, 0.66), shade * mix(1.0, farShade, smoothstep(80.0, 320.0, d)));
        if ((paintedTerrain() ? d < 55.0 : at.y < 1.6) && light < 0.30) {
            float under = crownShade(at, 0.0, 0xff) * (paintedTerrain() ? 1.0 : descending(1.6, 0.2, at.y));
            vec2 q = sunPlane(at);
            q += 0.1 * vec2(sin(ubo.time.w * 0.7 + q.y * 0.6), cos(ubo.time.w * 0.55 + q.x * 0.5));
            float leaks = smoothstep(0.50, 0.74, noise2(q * 1.05 + 3.0) * 0.3 + noise2(q * 2.1 + 3.0) * 0.62);
            c = mix(c, c * vec3(3.1, 2.25, 1.55), leaks * under * 0.75 * descending(0.30, 0.10, light));
        }
    }
    c += vec3(1.0, 0.93, 0.70) * shaftLight(eye, way, min(d, 52.0)) * (0.40 - 0.24 * toward * toward);
    float glow = pow(toward, 4.0);
    if (sky) return c + vec3(0.30, 0.33, 0.26) * glow;
    return mix(c, vec3(0.98, 0.92, 0.70), glow * (paintedTerrain() ? 0.21 : 0.36) * (1.0 - exp(-d / 55.0)));
}

vec3 fieldLens(vec3 c, vec2 uv) {
    float peak = max(c.r, max(c.g, c.b));
    if (peak > 0.65) c *= (0.65 + 0.50 * (1.0 - exp((0.65 - peak) / 0.90))) / peak;
    return c * (1.0 - dot(uv - 0.5, uv - 0.5) * 0.45);
}
