#include "sun_shadow.glsl"
#include "meadow_air.glsl"

layout(location = 0) in float up;
layout(location = 1) flat in vec3 rootColor;
layout(location = 2) flat in vec3 tipColor;
layout(location = 3) in vec3 world;
layout(location = 4) flat in vec3 shadowPosition;
layout(location = 5) flat in float thin;
layout(location = 6) flat in vec3 lamp;
layout(location = 0) out vec4 outColor;

void main() {
    vec3 paint = mix(rootColor, tipColor, smoothstep(0.05, 0.95, up) * (1.0 - thin * 0.55));
    float light = sunVisibility(shadowPosition, vec3(0, 1, 0));
    vec3 ray = normalize(world - daylightWorldPosition(ubo.cameraPosition.xyz));
    float through = pow(max(0.0, dot(ray, uSun)), 3.0) * up;
    vec3 c = sunlit(paint, light) + paint * lamp * (0.5 + up) + vec3(0.42, 0.55, 0.06) * through * light;
    outColor = vec4(inHaze(c, world), 1.0);
}
