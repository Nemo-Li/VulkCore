#version 450
#extension GL_GOOGLE_include_directive : require
#include "field_space.glsl"
#include "sun_shadow.glsl"

layout(set = 0, binding = 1) uniform sampler2D strokes;
layout(set = 0, binding = 3) uniform sampler2D rockFace;

layout(location = 0) in vec3 world;
layout(location = 1) in vec3 surface;
layout(location = 2) in vec3 lamp;
layout(location = 3) in vec3 profile; // height above terrain, stratum and total height
layout(location = 4) in vec4 appearance; // wear, hollows, sky exposure and tone
layout(location = 0) out vec4 outColor;

vec3 rockTexture(sampler2D tex, vec2 uv) {
    return texture(tex, vec2(uv.x, 1.0 - uv.y)).rgb;
}

// Project the brushwork on all three planes. Red and blue hold the two stroke sizes.
vec2 brushStrokes(vec3 weights) {
    const float scale = 0.33;
    return rockTexture(strokes, world.zy * scale).rb * weights.x
         + rockTexture(strokes, world.xz * scale).rb * weights.y
         + rockTexture(strokes, world.xy * scale + 0.37).rb * weights.z;
}

// Reorient each plane's local slope into world coordinates. The fourth
// component carries ridge and crevice detail at the same spatial frequency.
vec4 relief(vec3 weights, float scale, vec2 shiftX, vec2 shiftY, vec2 shiftZ) {
    vec3 x = rockTexture(rockFace, world.zy * scale + shiftX) - 0.5;
    vec3 y = rockTexture(rockFace, world.xz * scale + shiftY) - 0.5;
    vec3 z = rockTexture(rockFace, world.xy * scale + shiftZ) - 0.5;
    return vec4(0.0, x.y, x.x, x.z) * weights.x
         + vec4(y.x, 0.0, y.y, y.z) * weights.y
         + vec4(z.x, z.y, 0.0, z.z) * weights.z;
}

float strata(float layer, float strength) {
    float row = floor(layer);
    float dark = (fract(layer) - 0.5) / 0.07;
    float pale = (fract(layer) - 0.33) / 0.08;
    float broken = fieldNoise(vec2(world.x + world.z, world.z - world.x) * 0.8 + row * 3.0);
    float amount = smoothstep(0.50, 0.68, hash1(vec2(row, 5.0)) * 0.55 + broken * 0.55) * strength;
    return (1.0 - 0.24 * amount * exp(-dark * dark)) * (1.0 + 0.16 * amount * exp(-pale * pale));
}

void main() {
    vec3 face = normalize(surface);
    vec3 weights = pow(abs(face), vec3(6.0));
    weights /= weights.x + weights.y + weights.z;
    float detail = 1.0 - smoothstep(12.0, 55.0, distance(fieldEye(), world));
    vec2 brush = brushStrokes(weights) - 0.5;
    float broad = brush.x;
    float fine = brush.y * detail;
    float patchTone = fieldNoise(world.xz * 0.8 + world.y * 0.6) - 0.5;
    vec4 facets = relief(weights, 0.38462, vec2(0.0), vec2(0.0), vec2(0.37, 0.21));
    vec4 grain = relief(weights, 1.41, vec2(0.31), vec2(0.57), vec2(0.13));
    vec3 n = normalize(face - (facets.xyz + grain.xyz * 0.30) * 2.5);
    float crest = clamp(facets.w * 2.2, 0.0, 1.0);
    float crack = clamp(-facets.w * 2.1, 0.0, 1.0);

    // Bare stone varies from cool grey to sandstone between the thin strata.
    float height = profile.z;
    float level = smoothstep(0.35, 0.85, face.y);
    float warmth = clamp(appearance.w * 0.95 + broad * 0.9 + patchTone * 0.5 + level * 0.25, 0.0, 1.0);
    vec3 color = mix(vec3(0.3278, 0.3467, 0.3467), vec3(0.6105, 0.5457, 0.4179), warmth);
    color *= 1.0 + broad * 0.34 + fine * 0.26 + clamp(grain.w, -0.30, 0.04) * 0.8;
    float layer = profile.y * 3.0 + patchTone * 0.9 + fine * 0.12 + broad * 0.10;
    color *= strata(layer, (1.0 - level) * detail);
    color *= mix(vec3(1.0), vec3(0.46, 0.45, 0.52), clamp(appearance.y * 1.3, 0.0, 1.0) * 0.85);
    color *= mix(vec3(1.0), vec3(0.40, 0.39, 0.46), crack * 0.9);

    // Tint the base with the local soil or grass. Scale the transition to pebble height.
    float foot = profile.x / clamp(height * 0.9, 0.06, 1.0);
    float soil = smoothstep(0.42, 0.56, coverAt(world.xz).x);
    vec3 ground = mix(vec3(0.330, 0.400, 0.150), vec3(0.560, 0.440, 0.230), soil);
    float contact = descending(0.34, 0.0, foot + broad * 0.3 + patchTone * 0.3);
    color = mix(color, ground, 0.60 * contact * smoothstep(0.05, 0.40, height));

    // Moss grows on upward faces. A narrow band of damp rock borders it.
    float edge = patchTone * 0.50 + broad * 0.42 + fine * 0.34;
    float worn = appearance.x;
    float growth = face.y + (n.y - face.y) * 0.5 + edge * 0.5
                 + (fieldNoise(world.xz * 0.8 + 5.0) - 0.5) * 0.55 - 0.25 * worn
                 + 0.30 * descending(0.30, 0.0, profile.x + edge * 0.4) * (1.0 - soil)
                 - 0.6 * descending(0.32, 0.18, height);
    float moss = smoothstep(0.86, 0.86 + max(0.04, fwidth(growth)), growth);
    float damp = smoothstep(0.76, 0.86, growth) * (1.0 - moss);
    float tint = clamp(0.5 + broad * 1.3 + fine * 1.2 + (appearance.w - 0.5) * 0.5, 0.0, 1.0);
    vec3 green = mix(vec3(0.0704, 0.2159, 0.0331), vec3(0.2462, 0.4678, 0.0723), tint);
    green = mix(green, vec3(0.370, 0.560, 0.105), (1.0 - smoothstep(0.88, 0.99, growth)) * 0.5);
    float rubbed = max(worn * smoothstep(-0.30, 0.20, fine + broad + patchTone * 0.6), crest * 0.24);
    color = mix(color, vec3(0.860, 0.785, 0.610), rubbed * (0.45 + 0.40 * smoothstep(-0.2, 0.6, n.y)));
    color *= mix(vec3(1.0), vec3(0.62, 0.68, 0.55), damp);
    color = mix(color, green, moss);

    // Use the geometric normal for shadow bias and the chiselled normal for lighting.
    vec3 scene = (ubo.model * vec4(world + fieldOrigin, 1.0)).xyz;
    float visibility = sunVisibility(scene, face);
    float facing = dot(n, uSun);
    float light = visibility * smoothstep(0.08, 0.28, facing + broad * 0.08 + fine * 0.06);
    float sky = mix(appearance.z, max(appearance.z, 0.72), descending(0.18, 0.04, profile.x));
    float up = n.y * 0.5 + 0.5;
    vec3 lit = sunlit(color, 1.0) * mix(0.62, 1.10, smoothstep(0.08, 0.92, facing + broad * 0.06))
             * mix(0.70, 1.0, sky);
    vec3 shade = sunlit(color, 0.0) * vec3(1.42, 1.26, 1.06)
               * mix(0.92, 1.62, up * up) * mix(0.66, 1.06, sky);
    shade += color * vec3(0.100, 0.080, 0.030) * (1.0 - up) * (1.0 - smoothstep(0.0, 1.0, profile.x)) * sky
           + color * vec3(0.07, 0.10, 0.12) * rubbed * 1.8 * up;

    // A small pebble receives extra bounce light from the surrounding ground.
    vec3 bounce = color * vec3(0.200, 0.165, 0.095) * (0.4 + 0.6 * soil) * visibility;
    shade = mix(shade, shade * mix(0.80, 1.20, visibility) + bounce, descending(0.40, 0.10, height));
    float occlusion = mix(0.62, 1.0, smoothstep(-0.02, 0.24, foot + broad * 0.08));
    vec3 result = mix(shade, lit, light) * occlusion + color * lamp;
    outColor = vec4(fieldHaze(result, world), 1.0);
}
