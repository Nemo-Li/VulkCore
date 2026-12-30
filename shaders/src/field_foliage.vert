#version 450
#extension GL_GOOGLE_include_directive : require
#include "meadow_air.glsl"
#include "meadow_sway.glsl"

// A single tree is rooted at the object origin. The original clearing is a
// single batch with an identity transform and full leaf coverage.
layout(push_constant) uniform Object { mat4 transform; vec4 foliage; } object;
layout(location = 0) in vec3 position;
layout(location = 7) in vec4 foot;
layout(location = 8) in vec4 mass;
layout(location = 9) in vec4 spray;
layout(location = 10) in vec4 skin;
layout(location = 11) in vec4 tint;

layout(location = 0) out vec2 leafUv;
layout(location = 1) out vec3 world;
layout(location = 2) out vec3 paint;
layout(location = 3) out vec3 shadowAnchor;
layout(location = 4) out vec3 light;
layout(location = 5) out vec3 lamp;

// Parallel-transport the spray from the lobe normal onto the viewing plane.
// Keeping this basis continuous prevents the leaf clusters spinning at the poles.
vec3 facingCorner(vec3 normal, vec3 look, vec2 corner, float seed, float roll) {
    vec3 from = normalize(normal + (fract(seed * vec3(13.7,29.3,53.9)) - 0.5) * 0.9);
    vec3 f = normalize(mix(from, look, 0.95) + look * 0.03);
    vec3 side = normalize(cross(from, vec3(0.361,0.481,0.801)));
    vec3 rise = cross(from, side), v = cross(from, f);
    float c = dot(from, f), k = 1.0 / max(1.0 + c, 0.06);
    vec2 rotated = mat2(cos(roll), sin(roll), -sin(roll), cos(roll)) * corner;
    vec3 dir = side * rotated.x + rise * rotated.y;
    return dir * c + cross(v, dir) + v * dot(v, dir) * k;
}

void main() {
    bool casting = ubo.projection[3][3] > 0.5;
    float seed = tint.w;
    if (casting && seed > 0.40) {
        gl_Position = vec4(2,2,2,1);
        return;
    }
    float t = ubo.time.w;
    mat3 basis = mat3(object.transform);
    float scale = length(basis[1]);
    vec3 normal = basis * skin.xyz / scale;
    vec3 base = (object.transform * vec4(foot.xyz, 1.0)).xyz;
    vec3 local = basis * (mass.xyz + spray.xyz);
    vec3 p = base + local;
    vec2 wind = windAt(p.xz);
    p.xz += leaning(base, local.y);
    vec2 toss = vec2(sin(t * 2.3 + seed * 41.0), cos(t * 1.9 + seed * 67.0));
    p.xz += wind * 0.13 + toss * (0.012 + 0.035 * length(wind));
    p.y -= dot(wind, normal.xz) * 0.10 - toss.x * 0.012;
    float size = spray.w * scale * object.foliage.w * (casting ? 1.30 : 1.0);
    vec3 eye = daylightWorldPosition(ubo.cameraPosition.xyz);
    vec3 look = casting ? vec3(ubo.view[0][2],ubo.view[1][2],ubo.view[2][2]) : normalize(eye - p);
    if (!casting) {
        size *= smoothstep(0.55, 1.7, distance(eye, p) - size * 0.3);
        if (size < 0.02) { gl_Position = vec4(2,2,2,1); return; }
        vec3 off = p - daylightWorldPosition(ubo.playerPosition.xyz);
        float brush = (1.0 - smoothstep(0.25, 1.05, length(off.xz))) *
                      (1.0 - smoothstep(0.9, 1.7, off.y)) * ubo.playerPosition.w;
        p.xz += off.xz / max(length(off.xz), 0.05) * brush * 0.34;
        p.y -= brush * 0.10;
    }
    vec3 corner = facingCorner(normal, look, position.xy, seed,
        seed * 91.0 + toss.y * (0.05 + 0.16 * length(wind)));
    vec3 facing = normalize(normal + corner * 0.32);
    light = vec3(smoothstep(-0.30,0.92,dot(facing, uSun)) * skin.w,
                 1.0 - abs(dot(normal, look)), smoothstep(14.0,60.0,distance(eye, p)));
    shadowAnchor = p + normal * 0.25 + uSun * foot.w * scale * 1.9;
    p += corner * size * 0.5;
    world = p;
    paint = tint.rgb;
    vec2 cell = floor(fract(seed * vec2(17.3,31.7)) * 2.0);
    leafUv = (cell + position.xy * 0.5 + 0.5) * 0.5;
    leafUv.y = 1.0 - leafUv.y;
    vec4 scenePos = ubo.model * vec4(world, 1.0);
    lamp = casting ? vec3(0.0) : meadowLamp(scenePos.xyz, normalize(normal));
    gl_Position = ubo.projection * ubo.view * scenePos;
}
