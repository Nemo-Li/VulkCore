#version 450
#extension GL_GOOGLE_include_directive : require
#include "field_space.glsl"
#include "sun_shadow.glsl"
#include "scene_fog.glsl"

layout(push_constant) uniform RockObject {
    mat4 transform;
    layout(offset = 112) vec4 emission;
} rock;

layout(set = 0, binding = 1) uniform sampler2D strokes;
layout(set = 0, binding = 3) uniform sampler2D rockFace;

layout(location = 0) in vec3 world;
layout(location = 1) in vec3 surface;
layout(location = 2) in vec3 lamp;
layout(location = 3) in vec3 profile; // height above terrain, stratum and total height
layout(location = 4) in vec4 appearance; // wear, hollows, sky exposure and tone
layout(location = 5) in float soilMask;
layout(location = 6) flat in float cutFace;
layout(location = 0) out vec4 outColor;

#define MEADOW_MESH_ROCK
#include "meadow_rock.glsl"

void main() {
    // Project rock grain and moss in the pre-cut pose. Rotate the resulting
    // chiselled normal only for lighting, shadow bias and fog.
    bool sliced = cutFace >= 0.0;
    bool interior = cutFace > 0.0;
    vec3 placed = sliced ? (rock.transform * vec4(world, 1.0)).xyz : world;
    vec3 face = normalize(surface);
    vec3 weights = pow(abs(face), vec3(6.0));
    weights /= weights.x + weights.y + weights.z;
    float detail = 1.0 - smoothstep(12.0, 55.0, distance(fieldEye(), placed));
    StoneProjection stone = StoneProjection(world, dFdx(world), dFdy(world), weights);
    vec2 brush = brushStrokes(stone) - 0.5;
    float broad = brush.x;
    float fine = brush.y * detail;
    float patchTone = fieldNoise(world.xz * 0.8 + world.y * 0.6) - 0.5;
    vec4 facets = relief(stone, 0.38462, vec2(0.0), vec2(0.0), vec2(0.37, 0.21));
    vec4 grain = relief(stone, 1.41, vec2(0.31), vec2(0.57), vec2(0.13));
    // A fresh plane keeps the fine grain, with shallower relief than the weathered shell.
    vec3 n = normalize(face - facets.xyz * (interior ? 1.05 : 2.5) - grain.xyz * 0.75);
    float crest = clamp(facets.w * 2.2, 0.0, 1.0);
    float crack = clamp(-facets.w * 2.1, 0.0, 1.0);

    // Bare stone varies from cool grey to sandstone between the thin strata.
    float height = profile.z;
    float level = smoothstep(0.35, 0.85, face.y);
    float warmth = clamp(appearance.w * 0.95 + broad * 0.9 + patchTone * 0.5 + level * 0.25, 0.0, 1.0);
    vec3 color = mix(vec3(0.3278, 0.3467, 0.3467), vec3(0.6105, 0.5457, 0.4179), warmth);
    color *= 1.0 + broad * 0.34 + fine * 0.26 + clamp(grain.w, -0.30, 0.04) * 0.8;
    float layer = profile.y * 3.0 + patchTone * 0.9 + fine * 0.12 + broad * 0.10;
    color *= rockStrata(world, layer, (interior ? 0.65 : 1.0 - level) * detail);
    color *= mix(vec3(1.0), vec3(0.46, 0.45, 0.52), clamp(appearance.y * 1.3, 0.0, 1.0) * 0.85);
    color *= mix(vec3(1.0), vec3(0.40, 0.39, 0.46), crack * 0.9);

    // Tint the base with the local soil or grass. Scale the transition to pebble height.
    float foot = profile.x / clamp(height * 0.9, 0.06, 1.0);
    float soil = paintedTerrain() ? soilMask : smoothstep(0.42, 0.56, coverAt(world.xz).x);
    vec3 ground = mix(vec3(0.330, 0.400, 0.150), vec3(0.560, 0.440, 0.230), soil);
    float contact = descending(0.34, 0.0, foot + broad * 0.3 + patchTone * 0.3);
    if (!interior) color = mix(color, ground, 0.60 * contact * smoothstep(0.05, 0.40, height));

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
    if (!interior) {
        color *= mix(vec3(1.0), vec3(0.62, 0.68, 0.55), damp);
        color = mix(color, green, moss);
    }

    // Use the geometric normal for shadow bias and the chiselled normal for lighting.
    if (sliced) {
        face = mat3(rock.transform) * face;
        n = mat3(rock.transform) * n;
    }
    vec3 scene = (ubo.model * vec4(placed + fieldOffset(), 1.0)).xyz;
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
    if (interior) result += rock.emission.rgb * rock.emission.a * 0.12;
    outColor = vec4(paintedTerrain() ? applySceneFog(result, sceneFogAt(scene, true)) : fieldHaze(result, placed), 1.0);
}
