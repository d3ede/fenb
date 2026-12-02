// Match the recorded opaque city pass against the owner's local static models.
import fs from 'node:fs';
import path from 'node:path';
import {pathToFileURL} from 'node:url';
import {createHash} from 'node:crypto';

const [, , models, decoder, capture, output, tilePath] = process.argv;
if (!output) throw Error('Expected Model directory, FlyForge model.mjs, frame.jsonl and output path');
const {parseO3D} = await import(pathToFileURL(path.resolve(decoder)).href);
const digest = (data) => createHash('sha256').update(data).digest('hex');
const records = fs
  .readFileSync(capture, 'utf8')
  .trimEnd()
  .split(/\r?\n/)
  .map((line) => JSON.parse(line));
const images = new Map(records.filter((r) => r.kind === 'texture').map((r) => [r.id, r.firstMipSHA256]));
const scene = records.filter(
  (r) =>
    r.kind === 'draw' &&
    r.frame === 0 &&
    r.api === 'DrawIndexedPrimitive' &&
    r.primitiveType === 4 &&
    r.fvf === 0x112 &&
    r.vs === 0 &&
    r.ps === 0 &&
    r.states.zEnable[1] === 1 &&
    r.states.zWrite[1] === 1 &&
    !r.states.blend[1] &&
    !r.textures[1],
);
const signature = (hash, vertices, triangles) => [hash, vertices, triangles].join('/');
const drawKey = (r) => signature(images.get(r.textures[0]), r.vertices, r.primitives);
const wanted = new Set(scene.map(drawKey));
const textures = new Map(),
  matches = new Map(),
  rejected = new Set();
function textureHash(name) {
  if (textures.has(name)) return textures.get(name);
  let result;
  if (name && name === path.basename(name)) {
    const file = path.join(models, 'Texture', name);
    if (fs.existsSync(file)) {
      const b = fs.readFileSync(file);
      if (b.length >= 128 && b.toString('ascii', 0, 4) === 'DDS ') {
        const w = b.readUInt32LE(16),
          h = b.readUInt32LE(12),
          four = b.toString('ascii', 84, 88);
        const size = /^DXT[135]$/.test(four)
          ? Math.ceil(w / 4) * Math.ceil(h / 4) * (four === 'DXT1' ? 8 : 16)
          : (w * h * b.readUInt32LE(88)) / 8;
        if (size && 128 + size <= b.length) result = digest(b.subarray(128, 128 + size));
      }
    }
  }
  textures.set(name, result);
  return result;
}
for (const name of fs.readdirSync(models).filter((n) => /^obj_.*\.o3d$/i.test(n))) {
  let model;
  try {
    model = parseO3D(fs.readFileSync(path.join(models, name)));
  } catch {
    continue;
  }
  for (const mesh of model.meshes.filter((m) => m.type === 0))
    for (const group of mesh.groups) {
      const texture = mesh.textures[group.material],
        count = mesh.positions.length / 3;
      const key = signature(textureHash(texture), count, group.count / 3);
      if (!wanted.has(key) || rejected.has(key)) continue;
      const vertices = Buffer.alloc(count * 32);
      for (let i = 0; i < count; i++) {
        const values = [
          ...mesh.positions.slice(i * 3, i * 3 + 3),
          ...mesh.normals.slice(i * 3, i * 3 + 3),
          ...mesh.uvs.slice(i * 2, i * 2 + 2),
        ];
        values.forEach((v, j) => vertices.writeFloatLE(v, 32 * i + 4 * j));
      }
      const indices = Buffer.from(
        new Uint16Array(mesh.indices.slice(group.start, group.start + group.count)).buffer,
      );
      const hash = digest(Buffer.concat([vertices, indices]));
      const old = matches.get(key);
      if (old && old.hash !== hash) {
        rejected.add(key);
        matches.delete(key);
      } else matches.set(key, {name, texture, vertices, indices, hash});
    }
}
const chunks = [];
const uint = (v) => {
  const b = Buffer.alloc(4);
  b.writeUInt32LE(v);
  chunks.push(b);
};
const floats = (a) => chunks.push(Buffer.from(new Float32Array(a).buffer));
const blob = (a) => {
  uint(a.length);
  chunks.push(a);
};
const blocks = [...matches.keys()],
  ids = new Map(blocks.map((k, i) => [k, i]));
const atlases = [...new Set([...matches.values()].map((b) => b.texture))];
const draws = scene.filter((r) => ids.has(drawKey(r)));
if (!draws.length) throw Error('No verified city geometry');
uint(0x43545931);
uint(atlases.length);
for (const texture of atlases) blob(fs.readFileSync(path.join(models, 'Texture', texture)));
uint(blocks.length);
for (const key of blocks) {
  const b = matches.get(key);
  uint(atlases.indexOf(b.texture));
  blob(b.vertices);
  blob(b.indices);
}
uint(draws.length);
for (const draw of draws) {
  uint(ids.get(drawKey(draw)));
  floats(draw.transforms.world.m);
  for (const k of [
    'alphaTest',
    'alphaRef',
    'cull',
    'lighting',
    'ambient',
    'fogEnable',
    'fogColor',
    'fogStartBits',
    'fogEndBits',
  ])
    uint(draw.states[k][1]);
  floats(draw.light0.direction);
  floats(draw.material.diffuse);
}
const manifest = {
  sourceEligibleDraws: scene.length,
  matchedDraws: draws.length,
  materials: atlases,
  geometry: blocks.map((k) => matches.get(k).name),
};
uint(tilePath ? 1 : 0);
if (tilePath) {
  const tile = fs.readFileSync(tilePath),
    version = tile.readUInt32LE(0);
  uint(tile.readUInt32LE(4));
  uint(tile.readUInt32LE(8));
  const heights = 129 * 129;
  for (let i = 0; i < heights; i++) {
    const raw = tile.readFloatLE(12 + i * 4);
    if (!Number.isFinite(raw) || raw < 0 || raw >= 3000) throw Error('Unsupported land height');
    floats([raw % 1000]);
  }
  const terrain = records.filter((r) => r.kind === 'draw' && r.frame === 0 && r.fvf === 0x212 && r.vs === 0);
  const catalog = ['materials', 'grass-materials', 'winter-materials'].flatMap((name) =>
    JSON.parse(fs.readFileSync(new URL('./' + name + '.json', import.meta.url))),
  );
  const mapped = [];
  let at = 12 + heights * 4 + 256 * 2 + (version >= 2 ? 256 : 0);
  const n = tile.readUInt8(at++);
  for (let layer = 0; layer < n; layer++) {
    const terrainId = tile.readUInt16LE(at);
    at += 2;
    const patches = tile.subarray(at, at + 1024);
    at += 1024;
    const mask = tile.subarray(at, at + 65536);
    at += 65536;
    const maskHash = digest(mask);
    const r = terrain.find((r) => images.get(r.textures[1]) === maskHash);
    if (!r) continue;
    const hash = images.get(r.textures[0]);
    const tex = catalog.find((t) => t.uploadHash === hash || t.decodedHash === hash);
    if (!tex) throw Error('Unrecognized terrain texture');
    const data = fs.readFileSync(path.join(models, '..', tex.file));
    if (digest(data) !== tex.sourceHash) throw Error('Changed terrain texture');
    mapped.push({file: tex.file, data, patches, mask, base: terrainId === 0});
  }
  if (!mapped.length) throw Error('No matching terrain layers in this tile');
  uint(mapped.length);
  for (const layer of mapped) {
    uint(+layer.base);
    blob(layer.data);
    chunks.push(layer.mask, layer.patches);
  }
  manifest.terrain = {file: path.basename(tilePath), layers: mapped.map((t) => t.file)};
}
fs.writeFileSync(output, Buffer.concat(chunks));
fs.writeFileSync(output + '.json', JSON.stringify(manifest, null, 2));
console.log(
  `Matched ${draws.length}/${scene.length} city draws, ${blocks.length} mesh sections, ${atlases.length} materials.`,
);
