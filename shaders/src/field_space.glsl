#include "meadow_air.glsl"
#include "meadow_field.glsl"

// The baked layers use metres relative to the clearing. Both the camera
// and the cascade views must apply the same normalisation as the terrain.
vec3 fieldOffset() { return paintedTerrain() ? vec3(0.0) : fieldOrigin; }
vec3 fieldEye() { return daylightWorldPosition(ubo.cameraPosition.xyz) - fieldOffset(); }
vec3 walker() {
    vec3 p = daylightWorldPosition(ubo.playerPosition.xyz);
    return vec3(p.x, p.y - landHeight(p.xz), p.z);
}
vec3 fieldMid() {
    vec2 forward = -vec2(ubo.view[0][2], ubo.view[2][2]);
    vec2 ahead = fieldEye().xz + forward * 11.0 / max(length(forward), 0.00001);
    return vec3(ahead.x, 0.0, ahead.y);
}
vec3 fieldHaze(vec3 color, vec3 p) { return inHaze(color, p + fieldOrigin); }
float elevation(vec2 p) { return landHeight(p) - fieldOrigin.y; }

#ifdef FIELD_VERTEX
// 9 by 9 heights, packed after corner.xz and inverse grid spacing.
float driftSample(ivec2 p) {
    int index = 3 + p.x + p.y * 9;
    return ubo.driftSurface[index / 4][index % 4];
}
float driftHeight(vec2 at) {
    vec3 grid = ubo.driftSurface[0].xyz;
    vec2 cell = clamp((at - grid.xy) * grid.z, 0.0, 8.0);
    ivec2 p = min(ivec2(cell), ivec2(7));
    vec2 f = cell - vec2(p);
    return mix(mix(driftSample(p), driftSample(p + ivec2(1, 0)), f.x),
               mix(driftSample(p + ivec2(0, 1)), driftSample(p + ivec2(1)), f.x), f.y);
}

mat4 fieldView() {
    mat4 model = ubo.model;
    model[3] += model[1] * fieldOffset().y;
    return ubo.view * model;
}
vec3 sceneFromView(vec3 p) {
    return transpose(mat3(ubo.view)) * (p - ubo.view[3].xyz);
}
vec3 lamplight(vec3 at, vec3 n) {
    return meadowLamp(sceneFromView(at), transpose(mat3(ubo.view)) * n);
}
#endif
