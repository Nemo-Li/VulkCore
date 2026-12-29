// Run only against a trusted checkout of andrewtdiz/anime-meadow (2b8ebe1).
// These scripts create the actual Three.js geometry. Clay is not needed.
import {copyFileSync, mkdirSync, readFileSync, writeFileSync} from 'node:fs';
import {resolve} from 'node:path';
import {pathToFileURL, fileURLToPath} from 'node:url';
import ts from 'typescript';
import {registerHooks} from 'node:module';
import * as THREE from 'three';
import {GLTFLoader} from 'three/addons/loaders/GLTFLoader.js';

if (process.argv.length !== 4) {
    throw Error('Usage: node bake-meadow.mjs <anime-meadow checkout> <output directory>');
}
const root = resolve(process.argv[2]);
const output = resolve(process.argv[3]);
const scene = new THREE.Scene();
const models = new Map();
for (const name of ['rocks', 'scree']) {
    const path = 'assets/models/' + name + '.glb';
    const bytes = readFileSync(resolve(root, path));
    models.set(path, await new GLTFLoader().parseAsync(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset+bytes.length), ''));
}
globalThis.field = {scene, assets: {gltf: path => models.get(path), texture: () => new THREE.Texture()}};
const three = import.meta.resolve('three');
registerHooks({
    resolve(name, ctx, next) {
        if (name === 'three') return {url: three, shortCircuit: true};
        if (name === 'clay') return {url: 'data:text/javascript,export const {scene,assets}=globalThis.field;', shortCircuit: true};
        if (name.startsWith('.')) return {url: new URL(name.endsWith('.json') ? name : name + '.ts',ctx.parentURL).href, shortCircuit: true};
        return next(name, ctx);
    },
    load(url, ctx, next) {
        if (!url.endsWith('.ts') && !url.endsWith('.json')) return next(url, ctx);
        const source = readFileSync(fileURLToPath(url),'utf8');
        return {format:'module', shortCircuit:true, source:url.endsWith('.ts') ?
            ts.transpile(source,{module:ts.ModuleKind.ESNext, target:ts.ScriptTarget.ESNext}) : 'export default '+source};
    }
});
const field = name => import(pathToFileURL(resolve(root, 'src/field/' + name + '.ts')));
await field('rocks');
await field('butterflies');
// drift.ts normally uses an unseeded stream for the airborne particles.
// Limit the seeded stream to this one import, keeping the rest unchanged.
const random = Math.random;
let state = 4711;
try {
    Math.random = () => (state = (state * 16807 + 11) % 2147483647) / 2147483647;
    await field('drift');
} finally {
    Math.random = random;
}
(await field('falls')).updateFalls();
// Each prototype is indexed once. Interleave only occupied attributes on disk.
// The first four slots go to vertex locations 0..3. Each instance has up to
// five vec4 lanes at 7..11. The rock matrices also drive CPU collision.
const types = [
    ['Rock ', 'rock', ['aLayer', 'aLook'], ['matrix','aBase']],
    ['Grass sprigs','sprigs',['','aBlade'],['aSpot','aForm']],
    ['Grass on the hills','hills',['','aBlade'],['aTuft']],
    ['Flowers on the hills','small',[],['aSpot']],
    ['Flowers near','flowers',['aPart'],['aRoot','aForm']],
    ['Flowers far','discs',['aPart'],['aRoot','aForm']],
    ['Butterflies','wings',['uv','aPart'],['aHome','aWay','aSeat','aSeatForm']],
    ['Far country','ranges',['','aLook'],[]],
    ['Far trees','woods',['uv'],['aSpot','aWay']],
    ['Mist','mist',['aSoft'],[]],
    ['Shade of ','collar',['','aSoft'],['matrix','aBase']],
    ['Waterfall','falls',['aLook'],[]],
    ['Birds','birds',[],['aBird']],
    ['Butterfly glitter','glints',['uv'],['aHome','aWay','aSeat','aSeatForm','aGlint']],
    ['Drift','drift',['uv'],['aSpot','aWhat']],
];
const chunks = [];
function words(...values) { chunks.push(Buffer.from(new Uint32Array(values).buffer)); }
function interleave(object, attributes, count, stride) {
    const data = new Float32Array(count * stride);
    for (const [name, offset] of attributes) {
        if (!name) continue;
        const attr = name === 'matrix' ? object.instanceMatrix : object.geometry.attributes[name];
        if (attr.count !== count || offset + attr.itemSize > stride) throw Error(name);
        for (let i = 0; i < count; ++i) {
            for (let j = 0; j < attr.itemSize; ++j) data[i*stride + offset+j] = attr.array[i*attr.itemSize+j];
        }
    }
    return Buffer.from(data.buffer);
}
words(0x31444c46, types.length); // FLD1
for (const [id, [prefix, shader, [uv, color], lanes]] of types.entries()) {
    const objects = scene.children.filter(o => o.name === prefix || (prefix.endsWith(' ') && o.name.startsWith(prefix)));
    if (!objects.length) throw Error(prefix);
    words(id, objects.length);
    for (const obj of objects) {
        const g = obj.geometry;
        // The high detail mesh uses the same plants, including the same seed,
        // with the distance transition evaluated by both vertex shaders.
        const source = shader === 'flowers' ? scene.getObjectByName('Flowers far') : obj;
        const count = source.count;
        const vertexSize = color ? 12 : uv ? 8 : g.attributes.normal ? 6 : 3;
        const vertices = interleave(obj, [['position',0],[g.attributes.normal ? 'normal' : '',3],[uv,6],[color,8]],
                                    g.attributes.position.count, vertexSize);
        let width = 0;
        const instances = lanes.map(name => {
            const lane = [name,width];
            width += name === 'matrix' ? 16 : 4;
            return lane;
        });
        const data = interleave(source,instances,count,width);
        if (g.attributes.position.count > 65535) throw Error('Index overflow');
        words(g.attributes.position.count,vertexSize,g.index.count,count,width,+obj.castShadow);
        chunks.push(vertices, Buffer.from(new Uint16Array(g.index.array).buffer), data);
    }
}
mkdirSync(output, {recursive: true});
writeFileSync(resolve(output, 'field.bin'), Buffer.concat(chunks));
for (const name of ['cover.png', 'leaves.png', 'life.png', 'rock.png', 'rockface.png']) {
    copyFileSync(resolve(root, 'assets/textures/field', name), resolve(output, name));
}
copyFileSync(resolve(root, 'LICENSE'), resolve(output, 'LICENSE.txt'));
