/** Generate the standalone, texture-free example described in docs/21-anime-meadow.md. */
import { mkdir, writeFile } from 'node:fs/promises';
import { join } from 'node:path';
import {
  makeDocument,
  makeLayer,
  parseDocument,
  type Curve,
  type LayerKind,
} from '../src/core/model';
import { exportNativeEffect } from '../src/editor/native-effect';

const dir = process.argv[2];
if (!dir) throw new Error('请指定输出目录');
const doc = makeDocument('meadow-wind');
doc.id = 'meadow-wind';
doc.description = '草甸风切。先看普通混合的青绿风带，再单独打开花粉和短促的暖光。';
doc.duration = 1.2;
doc.loop = false;
doc.seed = 4711;
Object.assign(doc.settings, {
  bloomStrength: 0.34,
  bloomThreshold: 0.92,
  bloomRadius: 0.55,
  vignette: 0,
});

function curve(...points: [number, number][]): Curve {
  return {
    domain: 'layer',
    interpolation: 'smooth',
    keys: points.map(([time, value]) => ({ time, value })),
  };
}
function add(
  kind: LayerKind,
  id: string,
  name: string,
  start: number,
  duration: number,
  y: number,
) {
  const layer = makeLayer(kind, { id, name, start, duration });
  layer.transform.position = [0, y, 0];
  Object.assign(layer.material, {
    blending: 'normal',
    softness: 0,
    color: '#9afae4',
    secondaryColor: '#239889',
    intensity: 1,
  });
  doc.layers.push(layer);
  return layer;
}

doc.shaders = [
  {
    id: 'brush',
    name: '圆柱 · 风刃分色',
    profile: 'mesh',
    vertex: '',
    uniforms: [
      { name: 'uSpan', label: '弧长（圈）', type: 'float', default: 0.56, min: 0.1, max: 0.9 },
      { name: 'uPhase', label: '起始角（圈）', type: 'float', default: 0, min: -1, max: 1 },
      { name: 'uRim', label: '亮边宽度', type: 'float', default: 0.16, min: 0.02, max: 0.45 },
      { name: 'uCream', label: '迎风边', type: 'color', default: '#fff6cd' },
    ],
    fragment: /* glsl */ `
precision highp float;
in vec2 vUv;
uniform vec3 uTint, uSecondary, uCream;
uniform float uProgress, uOpacity, uIntensity, uSpan, uPhase, uRim;
out vec4 outColor;
void main() {
  // U wraps the cylinder. The tapered stroke travels in the positive U direction.
  float t = uProgress;
  float head = uPhase + 0.78 * (1.0 - (1.0 - t) * (1.0 - t)) - 0.27;
  float s = fract(head - vUv.x) / uSpan;
  float x = clamp(s, 0.0, 1.0);
  float width = pow(max(0.0, sin(3.141593 * pow(x, 0.73))), 0.8);
  float y = 2.0 * vUv.y - 1.0 + 0.16 * sin(x * 6.28) + 0.035 * sin(21.0 * x);
  float aa = clamp(fwidth(y), 0.008, 0.10);
  float lower = -0.56 * width + 0.06 * sin(x * 39.0) * width;
  float upper = 0.61 * width;
  float body = smoothstep(lower-aa, lower+aa, y) * (1.0-smoothstep(upper-aa, upper+aa, y));
  float strand = 1.0 - smoothstep(0.025 * width, 0.025 * width + aa, abs(y + 0.73 * width + 0.05));
  // Break the trailing edge and add a fine bristle outside the main stroke.
  float scratch = abs(y + width * (0.29 + 0.055*sin(x*14.0)));
  body *= 1.0 - 0.9 * smoothstep(0.31, 0.66, s) * (1.0-smoothstep(0.02, 0.02+aa, scratch));
  float bristle = 1.0 - smoothstep(0.015, 0.015+aa, abs(y - 0.78*width - 0.02));
  strand = max(strand, bristle * smoothstep(0.27, 0.6, x));
  float boundary = -0.34*width + 0.06*sin(x*10.0);
  float band = smoothstep(boundary-aa, boundary+aa, y);
  float rim = smoothstep(upper - uRim * width-aa, upper - uRim * width+aa, y);
  float wash = smoothstep(0.1, 0.8, x + 0.04*sin(9.0*y + 17.0*x));
  vec3 paint = mix(uSecondary, uTint, band) * mix(1.18, 0.88, wash);
  float glint = 1.0 - smoothstep(0.015, 0.015+aa, abs(y-0.1*sin(5.0*x)-0.14*width));
  rim = max(rim, glint * (1.0-smoothstep(0.24, 0.6, x)));
  paint = mix(paint, uCream * 1.25, max(rim, strand));
  float endFade = smoothstep(0.0, 0.035, s) * (1.0 - smoothstep(0.86, 1.0, s));
  float alpha = max(body, strand * 0.73) * endFade * uOpacity * mix(1.0, 0.60, wash);
  if (alpha < 0.002) discard;
  outColor = vec4(paint * uIntensity, alpha);
}`,
  },
  {
    id: 'eddy',
    name: '地面 · 断续气流',
    profile: 'mesh',
    vertex: '',
    uniforms: [],
    fragment: /* glsl */ `
precision highp float;
in vec2 vUv;
uniform vec3 uTint;
uniform float uProgress, uIntensity, uOpacity;
out vec4 outColor;
void main() {
  vec2 p = vUv * 2.0 - 1.0;
  float r = length(p);
  float a = atan(p.y, p.x + 1e-6) - 2.8*uProgress;
  float d = abs(r - 0.84 - 0.022*sin(3.0*a));
  float w = 0.032 * smoothstep(-0.6, 0.8, cos(3.0*a) + 0.36*sin(7.0*a));
  float mask = (1.0 - smoothstep(w, w+clamp(fwidth(r),0.001,0.08), d)) * smoothstep(0.0, 0.01, w);
  if (mask < 0.002) discard;
  outColor = vec4(uTint * uIntensity, mask * uOpacity);
}`,
  },
  {
    id: 'leaf',
    name: '卷叶 · 两面折色',
    profile: 'particle',
    vertex: '',
    uniforms: [],
    fragment: /* glsl */ `
precision highp float;
in vec2 vUv;
in float vAlive, vRandom, vLife;
uniform vec3 uTint, uSecondary;
uniform float uIntensity, uOpacity;
out vec4 outColor;
void main() {
  vec2 p = vUv*2.0 - 1.0;
  float roll = sin(vLife*7.0 + 6.28*vRandom);
  float w = max(0.0, 1.0-p.y*p.y) * (0.18 + 0.47*abs(roll));
  float x = p.x + 0.25*(1.0-p.y*p.y);
  float aa = clamp(fwidth(x), 0.02, 0.25);
  float coverage = 1.0 - smoothstep(w-aa, w+aa, abs(x));
  vec3 gold = vec3(1.0, 0.70, 0.14);
  vec3 lit = mix(uTint, gold, smoothstep(0.60, 0.70, vRandom));
  vec3 paint = mix(uSecondary, lit, smoothstep(-aa, aa, x*sign(roll)));
  float alpha = coverage * vAlive * uOpacity;
  if (alpha < 0.002) discard;
  outColor = vec4(paint * uIntensity, alpha);
}`,
  },
  {
    id: 'pollen',
    name: '花粉 · 十字闪点',
    profile: 'particle',
    vertex: '',
    uniforms: [],
    fragment: /* glsl */ `
precision highp float;
in vec2 vUv;
in float vAlive, vLife, vRandom;
uniform vec3 uTint;
uniform float uIntensity, uOpacity;
out vec4 outColor;
void main() {
  vec2 e = max(vec2(0.0), 1.0 - abs(vUv*2.0 - 1.0));
  float rays = pow(e.x, 12.0)*e.y*e.y + pow(e.y, 12.0)*e.x*e.x;
  float twinkle = 0.5 + 0.5 * sin(14.0*vLife+vRandom*6.28);
  float alpha = min(1.0, rays) * uOpacity * vAlive;
  if (alpha < 0.002) discard;
  outColor = vec4(uTint * uIntensity * (0.55+0.45*twinkle), alpha);
}`,
  },
];

const floor = add('mesh', 'ring', '落地风痕', 0.04, 0.51, 0.055);
Object.assign(floor.mesh, { shape: 'plane', orientation: 'horizontal', width: 1, height: 1 });
Object.assign(floor.material, { shaderId: 'eddy', color: '#fff6c7' });
floor.curves['mesh.width'] = floor.curves['mesh.height'] = curve(
  [0, 1.0],
  [0.34, 5.4],
  [0.51, 6.1],
);
floor.curves['material.opacity'] = curve([0, 0], [0.07, 0.9], [0.3, 0.7], [0.51, 0]);

for (const main of [false, true]) {
  const arc = add(
    'mesh',
    main ? 'blade' : 'echo',
    main ? '主风刃' : '回风细笔',
    main ? 0 : 0.08,
    main ? 0.61 : 0.66,
    main ? 1.84 : 1.22,
  );
  Object.assign(arc.mesh, { shape: 'cylinder', radius: 1, height: main ? 0.95 : 0.42 });
  arc.transform.rotation = main ? [0.32, 0, 0.34] : [-0.36, 0, -0.23];
  arc.material.shaderId = 'brush';
  arc.material.uniforms = main ? { uSpan: 0.56, uPhase: 0 } : { uSpan: 0.45, uPhase: 0.15 };
  if (!main) arc.material.color = '#e3fa9f';
  arc.curves['mesh.radius'] = curve([0, 0.44], [0.23, main ? 2.2 : 1.92], [arc.duration, 2.54]);
  arc.curves['material.opacity'] = curve(
    [0, 0],
    [0.08, main ? 0.96 : 0.82],
    [0.32, main ? 0.94 : 0.62],
    [arc.duration, 0],
  );
  arc.curves['uniforms.uRim'] = curve([0, 0.06], [0.22, 0.29], [arc.duration, 0.07]);
}
const leaf = add('particles', 'leaves', '草尖与卷叶', 0.07, 1.13, 0.96);
Object.assign(leaf.emitter, {
  shape: 'cone',
  angle: 83,
  radius: 1.24,
  count: 38,
  emissionWindow: 0.13,
  speed: 4.7,
  gravity: -5.8,
  drag: 1.4,
  turbulence: 0.48,
  rotationSpeed: 6.2,
  lifetime: 0.98,
  size: 0.19,
  stretch: 1.6,
});
Object.assign(leaf.material, { shaderId: 'leaf', color: '#c8ef63', secondaryColor: '#418349' });
const dust = add('particles', 'dust', '逆光花粉', 0.1, 0.91, 1.52);
Object.assign(dust.emitter, {
  shape: 'sphere',
  radius: 1.59,
  count: 48,
  emissionWindow: 0.16,
  speed: 2.8,
  gravity: -0.48,
  drag: 1.7,
  lifetime: 0.74,
  size: 0.34,
});
Object.assign(dust.material, {
  shaderId: 'pollen',
  color: '#fff2ac',
  blending: 'add',
  intensity: 3.5,
});
const sun = add('light', 'light', '瞬时暖光', 0.04, 0.37, 0.85);
sun.material.color = '#fff0ac';
Object.assign(sun.light, { distance: 3.3, decay: 2 });
sun.curves['light.intensity'] = curve([0, 0], [0.14, 5.0], [0.37, 0]);

const effect = parseDocument(doc);
const { blob } = await exportNativeEffect(effect, {
  position: [0, 2.8, 8.5],
  target: [0, 1.15, 0],
  fov: 40,
  aspect: 16 / 9,
});
await mkdir(dir, { recursive: true });
await writeFile(join(dir, 'meadow-wind.ignis.json'), JSON.stringify(effect, null, 2) + '\n');
await writeFile(join(dir, 'meadow-wind.vfx3d'), new Uint8Array(await blob.arrayBuffer()));
