export const funnelVertex = /* glsl */ `
precision highp float;
uniform float uTime, uLean;
out vec2 vUv;
out vec3 vViewPosition, vViewNormal;
void main() {
  float height = uv.y;
  float theta = uv.x * 6.2831853;
  vec2 radial = vec2(sin(theta), cos(theta));
  vec2 around = vec2(radial.y, -radial.x);
  float wave = theta * 3.0 + uTime * 13.0;
  float bottomRadius = 0.23 * (1.0 + 0.07 * sin(wave));
  float topRadius = 1.0 + 0.07 * sin(wave - 8.0);
  float radius = mix(bottomRadius, topRadius, height);
  float radiusSweep = 0.21 * mix(0.23 * cos(wave), cos(wave - 8.0), height);
  vec2 lean = vec2(sin(uTime * 8.0 + 3.2) * 0.12, -uLean);

  vec2 xz = radial * radius + lean * height;
  vec2 tangent = around * radius + radial * radiusSweep;
  vec2 slope = radial * (topRadius - bottomRadius) + lean;
  vec3 tangentAround = vec3(tangent.x, 0.0, tangent.y);
  vec3 tangentUp = vec3(slope.x, 1.0, slope.y);
  vec4 view = modelViewMatrix * vec4(xz.x, position.y, xz.y, 1.0);
  vUv = uv;
  vViewPosition = view.xyz;
  vViewNormal = normalMatrix * cross(tangentAround, tangentUp);
  gl_Position = projectionMatrix * view;
}
`;

const softIntersection = /* glsl */ `
uniform float uDepthEnabled, uSoftness;
uniform vec2 uResolution, uNearFar;
uniform sampler2D uSceneDepth;
float softIntersection(float viewDepth) {
  if (uDepthEnabled < 0.5 || uSoftness <= 0.001) return 1.0;
  float depth = texture(uSceneDepth, gl_FragCoord.xy / uResolution).r;
  float distance = uNearFar.x*uNearFar.y / (uNearFar.y-depth*(uNearFar.y-uNearFar.x));
  return clamp((distance-viewDepth) / uSoftness, 0.0, 1.0);
}
`;

export const funnelFragment = /* glsl */ `
precision highp float;
in vec2 vUv;
in vec3 vViewPosition, vViewNormal;
uniform sampler2D uTexture, uGradient;
uniform vec3 uTint, uSecondary;
uniform float uTime, uIntensity, uOpacity, uTwist, uSpin, uPhase, uBandWidth;
out vec4 outColor;
${softIntersection}
void main() {
  float height = vUv.y;
  float angle = vUv.x + uTime * uSpin + uPhase;
  float wispWave = sin(6.2831853 * (3.0 * vUv.x + height * 0.4) + uTime * 7.0);
  float ribbonPhase = height * uTwist - angle + 0.065 * sin(height * 8.0 + uTime * 5.0);
  float width = uBandWidth * (0.90 + 0.10 * wispWave);
  float across = (fract(ribbonPhase) - 0.5) / width + 0.5;
  float alongPhase = 2.0 * angle + height * 0.25 + wispWave * 0.07;
  float along = fract(alongPhase);
  // Differentiate before wrapping so the texture seam cannot select a coarse mip level.
  vec2 texturePhase = vec2(alongPhase, ribbonPhase);
  vec2 gradientScale = vec2(1.0, 1.0 / width);
  vec4 wind = textureGrad(uTexture, vec2(along, clamp(across, 0.0, 1.0)),
                          dFdx(texturePhase) * gradientScale, dFdy(texturePhase) * gradientScale);
  float alongFade = smoothstep(0.015, 0.23, min(along, 1.0 - along));
  float acrossFade = smoothstep(0.02, 0.27, min(across, 1.0 - across));
  float heightFade = smoothstep(0.0, 0.27, height) * (1.0 - smoothstep(0.58, 1.0, height));
  vec3 toCamera = isOrthographic ? vec3(0.0, 0.0, 1.0) : normalize(-vViewPosition);
  float facing = abs(dot(normalize(vViewNormal), toCamera));
  // Let each wisp disappear before it reaches the visible silhouette of the funnel mesh.
  float silhouetteFade = smoothstep(0.12, 0.62, facing);
  float coverage = sqrt(wind.a) * smoothstep(0.015, 0.20, wind.a);
  float alpha = coverage * alongFade * acrossFade * heightFade * silhouetteFade *
                uOpacity * softIntersection(-vViewPosition.z);
  if (alpha < 0.001) discard;

  vec4 ramp = texture(uGradient, vec2(clamp(0.18 + 0.38 * height + 0.20 * across, 0.0, 1.0), 0.5));
  float brightness = max(wind.r, max(wind.g, wind.b));
  vec3 color = mix(uSecondary, uTint, clamp(brightness * 1.75, 0.0, 1.0));
  color = mix(color, ramp.rgb * 1.7 + color * 0.40, ramp.a * 0.22);
  outColor = vec4(color * uIntensity, alpha);
}
`;

export const castFragment = /* glsl */ `
precision highp float;
in vec2 vUv;
in float vViewDepth;
uniform sampler2D uTexture, uGradient;
uniform vec3 uTint;
uniform float uProgress,uOpacity,uIntensity,uMaskFromRgb;
out vec4 outColor;
${softIntersection}
void main() {
  vec4 texel = texture(uTexture, vUv);
  vec4 ramp = texture(uGradient, vec2(0.08+uProgress*0.68,0.5));
  float mask = mix(texel.a, max(texel.r,max(texel.g,texel.b)), uMaskFromRgb);
  vec3 color = mix(uTint, ramp.rgb * 1.4, 0.45*ramp.a);
  float alpha = mask * uOpacity * softIntersection(vViewDepth);
  if (alpha < 0.003) discard;
  outColor = vec4(color*uIntensity,alpha);
}
`;

export const dustFragment = /* glsl */ `
precision highp float;
in vec2 vUv;
in float vLife, vRandom, vAlive, vViewDepth;
uniform sampler2D uTexture;
uniform vec3 uTint;
uniform float uOpacity,uIntensity,uAtlas,uUseColor;
out vec4 outColor;
${softIntersection}
void main() {
  float frame = floor(vRandom*4.0);
  vec2 tile = vec2(mod(frame,2.0),floor(frame*0.5));
  vec2 atlasUv = (mix(vec2(0.008), vec2(0.992),vUv)+tile)*0.5;
  vec4 texel = texture(uTexture, mix(vUv,atlasUv,uAtlas));
  vec2 tileEdge = min(vUv, 1.0 - vUv);
  float edgeFade = smoothstep(0.0, 0.11, min(tileEdge.x, tileEdge.y));
  float alpha = texel.a * edgeFade * vAlive * uOpacity * softIntersection(vViewDepth);
  if (alpha < 0.003) discard;
  outColor = vec4(mix(uTint, texel.rgb*uTint*2.0, uUseColor)*uIntensity,alpha);
}
`;
