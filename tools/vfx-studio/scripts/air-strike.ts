import { writeFile } from 'node:fs/promises';
import { makeDocument, makeLayer, parseDocument } from '../src/core/model';

const doc = makeDocument('Air strike');
doc.id = 'air-strike';
doc.duration = 1.37;
doc.loop = false;
doc.shaders = [
  {
    id: 'edge',
    name: 'Sweeping blade',
    profile: 'mesh',
    vertex: '',
    uniforms: [],
    fragment: /* glsl */ `
precision highp float;
in vec2 vUv;
uniform float uProgress, uIntensity;
uniform vec3 uTint;
out vec4 outColor;
void main() {
  // Wrap a tapered, white-hot edge around the target. Leave the center open.
  float t = uProgress;
  float tail = fract(0.75*t - vUv.x + 0.3);
  float span = min(t*1.9, 0.61);
  if (tail > span || span <= 0.0) discard;
  float width = sin(3.14159 * pow(tail/span, 0.66));
  float d = abs(2.0*vUv.y-1.0) / max(width, 0.001);
  float core = 1.0-smoothstep(0.0, 0.19, d);
  float glow = 1.0-smoothstep(0.0, 1.0, d);
  float fade = 1.0-smoothstep(0.40, 1.0, t);
  outColor = vec4(mix(uTint, vec3(1.0,0.85,0.46), core)*uIntensity,
                  fade*(0.68*core+0.32*glow));
}`,
  },
];

for (const [i, [start, tilt, yaw, roll]] of [
  [0.25, 0.32, 0, -0.44],
  [0.47, -0.54, 2.2, 0.62],
  [0.69, 0.12, 4.3, -0.22],
  [0.91, 1.35, 0.75, 0.1],
].entries()) {
  const cut = makeLayer('mesh', { id: 'cut-' + i, name: 'Cut ' + (i + 1), start, duration: 0.24 });
  cut.transform.position = [0, 0, 0];
  cut.transform.rotation = [tilt, yaw, roll];
  Object.assign(cut.mesh, { shape: 'cylinder', radius: i === 3 ? 1.43 : 1.26, height: 0.48 });
  Object.assign(cut.material, { shaderId: 'edge', color: '#ff670d', intensity: 3.6 });
  doc.layers.push(cut);
}
await writeFile(process.argv[2], JSON.stringify(parseDocument(doc), null, 2) + '\n');
