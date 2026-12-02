// Extract anonymous positions and the native Direct3D particle submission order.
// The two inputs may be different recordings of the same location.
import fs from 'node:fs';
import path from 'node:path';
import {createHash} from 'node:crypto';

const [, , ownersPath, framePath, outputPath, clientDirectory] = process.argv;
if (!outputPath) throw new Error('Usage: node tools/prepare-crowd-benchmark.mjs scene-owners.txt frame.jsonl scene.bin [client-directory]');
const actors = [];
for (const line of fs.readFileSync(ownersPath, 'utf8').split(/\r?\n/)) {
  const match = /^ACTOR .*?player=([01]) .*?xyz=([^ ]+)$/.exec(line);
  if (match) actors.push([Number(match[1]), ...match[2].split(',').map(Number)]);
}

const fans = [];
const textures = new Map();
const knownImages = new Map();
let view, projection;
for (const line of fs.readFileSync(framePath, 'utf8').trimEnd().split(/\r?\n/)) {
  const d = JSON.parse(line);
  if (d.kind === 'texture') knownImages.set(d.id,d);
  if (d.kind !== 'draw') continue;
  if (d.frame !== 0) break;
  if (d.api !== 'DrawPrimitive' || d.primitiveType !== 6 || d.primitives !== 2 ||
      d.firstVertex !== 0 || d.fvf !== 0x102 || d.vs || d.ps ||
      d.stream0?.pool !== 2 || d.stream0.usage !== 8 || d.stream0.bytes !== 80 ||
      d.stream0.offset !== 0 || d.stream0.stride !== 20) continue;
  const state = name => {
    const [hr, value] = d.states[name] ?? [];
    if (hr !== 0) throw new Error('Missing capture state: ' + name);
    return value;
  };
  if (!state('blend') || !state('zEnable') || state('zWrite') || state('lighting') ||
      state('alphaTest') || state('stencil') || state('cull') !== 1) continue;
  const texture = d.textures[0];
  if (texture <= 0) throw new Error('This capture exhausted its texture catalog. Select a frame with known texture identities.');
  if (!textures.has(texture)) textures.set(texture, textures.size);
  view ??= d.transforms.view.m;
  projection ??= d.transforms.projection.m;
  if (d.transforms.view.m.some((v,i) => v !== view[i]) || d.transforms.projection.m.some((v,i) => v !== projection[i]))
    throw new Error('The particle pass uses multiple cameras.');
  fans.push({texture: textures.get(texture), source: state('srcBlend'), dest: state('dstBlend'),
    fog: state('fogEnable'), world: d.transforms.world.m});
}
if (!actors.length || actors.length > 5000 || !fans.length || fans.length > 65536 || textures.size > 256)
  throw new Error('Expected a bounded actor snapshot and at least one recorded native fan.');
const chunks = [];
function uint(value) {
  const bytes = Buffer.alloc(4);
  bytes.writeUInt32LE(value);
  chunks.push(bytes);
}
function floats(values, length) {
  if (values.length !== length || !values.every(Number.isFinite)) throw new Error('Invalid recorded vector or matrix.');
  const bytes = Buffer.alloc(length * 4);
  values.forEach((value,i) => bytes.writeFloatLE(value, i * 4));
  chunks.push(bytes);
}
uint(0x43524433); uint(actors.length); uint(fans.length); uint(textures.size);
floats(view,16); floats(projection,16);
for (const [player,...position] of actors) { uint(player); floats(position,3); }
for (const fan of fans) {
  uint(fan.texture); uint(fan.source); uint(fan.dest); uint(fan.fog);
  floats(fan.world,16);
}
const catalog = JSON.parse(fs.readFileSync(new URL('./sfx-materials.json',import.meta.url),'utf8'));
for (const texture of textures.keys()) {
  let dds = Buffer.alloc(0);
  if (clientDirectory) {
    const image = knownImages.get(texture);
    const asset = catalog.find(entry => entry.sha256 === image?.firstMipSHA256);
    if (!asset || image.format !== 21) throw new Error('Missing matching ARGB8 material for particle texture ' + texture);
    dds = fs.readFileSync(path.join(clientDirectory,asset.file));
    if (dds.length > 16*1024*1024 || createHash('sha256').update(dds).digest('hex') !== asset.rawHash)
      throw new Error('Source texture did not match the catalog: ' + asset.file);
  }
  uint(dds.length); chunks.push(dds);
}
fs.writeFileSync(outputPath, Buffer.concat(chunks));
console.log(`Prepared ${actors.length} actors (${actors.filter(a => a[0]).length} players), ${fans.length} fans, ${textures.size} materials.`);
