#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_fog.glsl"
#include "sky_clouds.glsl"
#include "sun_shadow.glsl"

layout(location = 0) in vec3 scenePos;
layout(location = 1) in vec3 surface;
layout(location = 2) in vec4 paint; // linear pigment + surface marker (rock -1, opaque 0, leaves >0)
layout(location = 0) out vec4 outColor;

void main() {
    vec3 n = normalize(surface);
    vec3 sun = normalize(ubo.sunLightDirection.xyz);
    float vis = sunVisibility(scenePos, sunReceiverNormal(scenePos)) * skyCloudSunTransmission(scenePos);
    float ndl = dot(n, sun);
    float ramp = 0.65 * smoothstep(-0.27, 0.55, ndl) + 0.35 * smoothstep(0.45, 0.82, ndl);
    vec3 shade = ubo.ambientLight.rgb * ubo.ambientLight.w * vec3(0.46, 0.58, 0.84);
    vec3 direct = ubo.sunLightColor.rgb * ubo.sunLightDirection.w * vis;
    vec3 pigment = paint.rgb;
    vec3 p = daylightWorldPosition(scenePos);
    if (paint.a < 0.0) {
        float flakes = mistNoise(p.xz * 18.0 + p.y * 11.0) * 0.5 + mistNoise(p.zy * 24.0 - p.x * 9.0) * 0.5;
        float grain = mistNoise(p.xz * 5.0 + p.y * 2.0) * 0.51 + mistNoise(p.xy * 7.0 + p.z * 3.0) * 0.49;
        float band = fract(p.y * 5.0 + p.x * 0.53 + p.z * 0.6 + grain * 0.39);
        float moss = smoothstep(0.62, 0.80, n.y + 0.74 * (grain - 0.5) + 0.44 * (flakes - 0.5));
        pigment *= 0.78 + 0.32 * grain + 0.24 * flakes - 0.18 * smoothstep(0.79, 0.97, band);
        pigment = mix(pigment, vec3(0.23, 0.38, 0.038) * (0.6 + flakes), moss);
    } else if (paint.a == 0.0) {
        float bark = mistNoise(p.xz * 9.0 + vec2(0.0, p.y * 0.48));
        pigment *= 0.73 + 0.42 * bark + 0.12 * smoothstep(0.53, 0.56, bark);
    }
    vec3 lit = pigment * (shade + direct * ramp * 0.69);
    // Sunlit outer leaves and cool bounce in the underside of each crown.
    float rim = pow(max(0.0, 1.0 - abs(dot(n, normalize(ubo.cameraPosition.xyz - scenePos)))), 3.0);
    lit += max(paint.a, 0.0) * (paint.rgb * direct * vec3(0.52, 0.34, 0.10) * (rim + 0.15)
        + vec3(0.005, 0.038, 0.052) * (1.0 - ramp));
    outColor = vec4(applySceneFog(lit, sceneFogAt(scenePos)), 1.0);
}
