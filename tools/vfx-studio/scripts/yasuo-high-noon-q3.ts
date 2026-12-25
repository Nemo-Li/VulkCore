import { readFile, writeFile } from 'node:fs/promises';
import {
  makeDocument,
  makeLayer,
  parseDocument,
  type Curve,
  type Layer,
  type ShaderAsset,
} from '../src/core/model';
import {
  castFragment,
  dustFragment,
  funnelFragment,
  funnelVertex,
} from './yasuo-high-noon-q3-shaders';

const output = process.argv[2];
if (!output) throw new Error('Usage: npx tsx scripts/yasuo-high-noon-q3.ts output.ignis.json');

const textures = {
  wind: 'yasuo_skin01_q_tonado_wind_cas',
  midRamp: 'color_yasuo_skin01_tornado_mid',
  windRamp: 'color_yasuo_skin01_wind_swirl',
  groundRamp: 'color_yasuo_skin01_tornado_ground_mis',
  ground: 'yasuo_q_tornado_ground_shape_cas',
  dust: 'yasuo_q_smoke',
  dirt: 'yasuo_base_q_ground_dirt_mis',
  flash: 'yasuo_skin01_q_muzzle_cas',
  fragments: 'yasuo_skin01_q_muzzle_frag',
};

const launch = 0.25;
const flight = 0.92;
const doc = makeDocument('Yasuo High Noon — Q3');
doc.id = 'yasuo-high-noon-q3';
doc.description = 'High Noon Yasuo Q3. The scene binding drives world-space travel after the cast.';
doc.duration = launch + flight;
doc.loop = false;
doc.settings = { ...doc.settings, bloomStrength: 0.36, bloomThreshold: 0.9, vignette: 0.05 };
doc.assets = await Promise.all(
  Object.entries(textures).map(async ([id, name]) => {
    const url = new URL(
      `../../../assets/textures/vfx/yasuo/high_noon/${name}.png`,
      import.meta.url,
    );
    const data = await readFile(url);
    return {
      id,
      name: `${name}.png`,
      type: 'texture',
      src: `data:image/png;base64,${data.toString('base64')}`,
      colorSpace: 'srgb',
      bytes: data.length,
    } as const;
  }),
);

const number = (name: string, value: number): ShaderAsset['uniforms'][number] => ({
  name,
  type: 'float',
  default: value,
});
const gradient: ShaderAsset['uniforms'][number] = {
  name: 'uGradient',
  type: 'texture',
  default: '',
};
doc.shaders = [
  {
    id: 'funnel',
    name: 'Twisting wind',
    profile: 'mesh',
    vertex: funnelVertex,
    fragment: funnelFragment,
    uniforms: [
      gradient,
      number('uLean', 0.15),
      number('uTwist', 1.8),
      number('uSpin', 2.5),
      number('uPhase', 0),
      number('uBandWidth', 0.6),
    ],
  },
  {
    id: 'cast',
    name: 'Cast and ground marks',
    profile: 'mesh',
    vertex: '',
    fragment: castFragment,
    uniforms: [gradient, number('uMaskFromRgb', 0)],
  },
  {
    id: 'dust',
    name: 'Debris and dust sheets',
    profile: 'particle',
    vertex: '',
    fragment: dustFragment,
    uniforms: [number('uAtlas', 0), number('uUseColor', 1)],
  },
];

function curve(...points: [number, number][]): Curve {
  return {
    interpolation: 'smooth',
    domain: 'layer',
    keys: points.map(([time, value]) => ({ time, value })),
  };
}

function addLayer(
  kind: Layer['kind'],
  id: string,
  name: string,
  values: Omit<Partial<Layer>, 'material' | 'emitter' | 'mesh' | 'transform'> & {
    material: Partial<Layer['material']>;
    transform: Partial<Layer['transform']>;
    mesh?: Partial<Layer['mesh']>;
    emitter?: Partial<Layer['emitter']>;
  },
) {
  const { material, transform, mesh, emitter, ...timing } = values;
  const layer = makeLayer(kind, { id, name, ...timing });
  layer.material = {
    ...layer.material,
    softness: 0.12,
    intensity: 1,
    blending: 'normal',
    ...material,
  };
  layer.transform = { ...layer.transform, ...transform };
  Object.assign(layer.mesh, mesh);
  Object.assign(layer.emitter, emitter);
  doc.layers.push(layer);
}

const launchFlash = curve([0, 0], [0.036, 0.95], [0.12, 0]);
addLayer('mesh', 'ground-cast', 'Ground burst', {
  start: 0.15,
  duration: 0.34,
  transform: { position: [0, 0.04, 0] },
  mesh: { shape: 'plane', width: 1.8, height: 1.8 },
  material: {
    shaderId: 'cast',
    textureId: 'ground',
    color: '#b66d3c',
    softness: 0,
    uniforms: { uGradient: 'groundRamp' },
  },
  curves: { 'material.opacity': curve([0, 0], [0.1, 0.75], [0.28, 0]) },
});
addLayer('mesh', 'muzzle', 'Muzzle flash', {
  start: 0.2,
  duration: 0.12,
  transform: { position: [0, 0.74, 0.08] },
  mesh: { shape: 'plane', orientation: 'vertical', width: 1.38, height: 1.45 },
  material: {
    shaderId: 'cast',
    textureId: 'flash',
    color: '#ffd498',
    blending: 'add',
    intensity: 2.2,
    uniforms: { uGradient: 'groundRamp', uMaskFromRgb: 1 },
  },
  curves: { 'material.opacity': launchFlash },
});
addLayer('particles', 'cast-fragments', 'Cast fragments', {
  start: 0.215,
  duration: 0.27,
  transform: { position: [0, 0.43, 0] },
  material: {
    shaderId: 'dust',
    textureId: 'fragments',
    color: '#e8a160',
    intensity: 1.3,
    uniforms: { uAtlas: 1, uUseColor: 0 },
  },
  emitter: {
    shape: 'cone',
    radius: 0.24,
    angle: 75,
    count: 12,
    emissionWindow: 0.035,
    lifetime: 0.22,
    size: 0.28,
    speed: 3.4,
    gravity: -5,
    rotationSpeed: 5,
  },
});

addLayer('particles', 'dust-wake', 'Low dust wake', {
  start: launch,
  duration: flight,
  transform: { position: [0, 0.2, -0.6] },
  material: {
    shaderId: 'dust',
    textureId: 'dust',
    color: '#b58a64',
    opacity: 0.78,
    uniforms: { uAtlas: 1 },
  },
  emitter: {
    mode: 'continuous',
    count: 52,
    rate: 58,
    emissionWindow: 0.68,
    shape: 'ring',
    radius: 0.62,
    lifetime: 0.3,
    size: 1.32,
    speed: 1.8,
    gravity: 1.3,
    drag: 1,
    rotationSpeed: -1.7,
  },
  curves: { 'material.opacity': curve([0, 0], [0.11, 0.82], [0.7, 0.72], [flight, 0]) },
});

for (const wind of [
  {
    id: 'inner',
    name: 'Red inner spiral',
    radius: 0.69,
    height: 1.78,
    bottom: 0.18,
    ramp: 'midRamp',
    color: '#e9cb9c',
    shade: '#97644e',
    intensity: 1.02,
    peakOpacity: 0.49,
    spin: 2.65,
    twist: 2.3,
    phase: 0.53,
    band: 0.74,
  },
  {
    id: 'outer',
    name: 'Amber outer spiral',
    radius: 1.12,
    height: 2.15,
    bottom: 0.24,
    ramp: 'windRamp',
    color: '#ebe5d9',
    shade: '#aea297',
    intensity: 0.94,
    peakOpacity: 0.38,
    spin: 2.38,
    twist: 1.93,
    phase: 0,
    band: 0.58,
  },
  {
    id: 'base',
    name: 'Low amber gust',
    radius: 0.95,
    height: 0.76,
    bottom: 0,
    ramp: 'groundRamp',
    color: '#efc487',
    shade: '#a7643f',
    intensity: 1.24,
    peakOpacity: 0.65,
    spin: 3.33,
    twist: 1.28,
    phase: 0.44,
    band: 0.72,
  },
]) {
  addLayer('mesh', `wind-${wind.id}`, wind.name, {
    start: launch,
    duration: flight,
    transform: { position: [0, wind.bottom + wind.height / 2, 0] },
    mesh: { shape: 'cylinder', radius: wind.radius, height: wind.height },
    material: {
      shaderId: 'funnel',
      textureId: 'wind',
      color: wind.color,
      secondaryColor: wind.shade,
      intensity: wind.intensity,
      uniforms: {
        uGradient: wind.ramp,
        uSpin: wind.spin,
        uTwist: wind.twist,
        uPhase: wind.phase,
        uBandWidth: wind.band,
      },
    },
    curves: {
      'material.opacity': curve(
        [0, 0],
        [0.09, wind.peakOpacity],
        [0.74, wind.peakOpacity],
        [flight, 0],
      ),
      'mesh.radius': curve(
        [0, wind.radius * 0.72],
        [0.16, wind.radius],
        [flight, wind.radius * 1.12],
      ),
    },
  });
}

addLayer('particles', 'lifted-dirt', 'Lifted grit', {
  start: launch,
  duration: flight,
  transform: { position: [0, 0.13, -0.1] },
  material: {
    shaderId: 'dust',
    textureId: 'dirt',
    color: '#d79867',
    intensity: 1.25,
    uniforms: { uAtlas: 1, uUseColor: 0 },
  },
  emitter: {
    mode: 'continuous',
    count: 45,
    rate: 62,
    emissionWindow: 0.62,
    shape: 'cone',
    radius: 0.73,
    angle: 56,
    lifetime: 0.27,
    size: 0.36,
    speed: 2.8,
    gravity: -5,
    rotationSpeed: 5,
  },
  curves: { 'material.opacity': curve([0, 0], [0.1, 0.85], [0.7, 0.7], [flight, 0]) },
});

await writeFile(output, JSON.stringify(parseDocument(doc), null, 2) + '\n');
