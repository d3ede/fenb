// Match the recorded opaque city pass against the owner's local static models.
import fs from 'node:fs';
import path from 'node:path';
import {pathToFileURL} from 'node:url';
import {createHash} from 'node:crypto';

const [, , models, decoder, capture, output, tilePath, extra] = process.argv;
if (extra && extra !== '--crowd-passes') throw Error('Expected --crowd-passes');
if (tilePath === '--crowd-passes' || process.argv.length > 8)
  throw Error('Supply the matching land tile before --crowd-passes');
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
const shadow = extra ? records.filter((r) => r.kind === 'draw' && r.frame === 0 &&
  r.target[0] === 2048 && r.target[1] === 2048 && r.target[2] === 23 && r.fvf === 0x112 &&
  r.api === 'DrawIndexedPrimitive' && r.primitiveType === 4 && !r.vs && !r.ps) : [];
const wanted = new Set([...scene, ...shadow].map(drawKey));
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
if (extra) {
  if (!shadow.length) throw Error('No matching RGB565 shadow capture');
  if (scene[0].target[3] !== 8) throw Error('Market replay requires a captured 8x MSAA world target');
  const {view, projection} = shadow[0].transforms;
  const matched = shadow.filter((r) => ids.has(drawKey(r)));
  if (!matched.length || shadow.some((r) => String(r.transforms.view.m) !== String(view.m) ||
      String(r.transforms.projection.m) !== String(projection.m))) throw Error('Invalid shadow camera');
  uint(0x43505831);
  floats(view.m);
  floats(projection.m);
  uint(matched.length);
  for (const r of matched) {
    uint(ids.get(drawKey(r)));
    floats(r.transforms.world.m);
    uint(r.states.alphaTest[1]);
    uint(r.states.alphaRef[1]);
    uint(r.states.cull[1]);
  }
  // The captured vendor loop binds left, center and right A1R5G5B5 tiles in this order.
  const vendorTiles = ['c49dabb0c38f8a4c2b868fbad43ee36357757fc229b16f1b5cbb31e3665501e2',
    '747c06ae853d96695def1829dd4bc262773beff2694528ed6dc88ec079f79953',
    'ffd6c8779acdfaf80c01f09bbe747972d3040e4bdc58d1c32440ad5ae8bcd7ba'];
  const hud = records.filter((r) => r.kind === 'draw' && r.frame === 0);
  const shops = hud.filter((r, i) => vendorTiles.every((hash, j) => {
    const tile = hud[i + j];
    return tile?.fvf === 0x104 && tile.api === 'DrawPrimitiveUP' && tile.primitives === 2 &&
      images.get(tile.textures[0]) === hash;
  })).length;
  if (!shops) throw Error('No captured vendor panels');
  uint(shops);
  for (const name of ['left', 'center', 'right'])
    blob(fs.readFileSync(path.join(models, '..', 'Theme', 'Default', 'texDialogBox_' + name + '.tga')));
  manifest.passes = {shadowRigidMatched: matched.length, shadowRigidCaptured: shadow.length,
    shops, sceneSamples: scene[0].target[3], shadowSize: shadow[0].target.slice(0,2)};
}
fs.writeFileSync(output, Buffer.concat(chunks));
fs.writeFileSync(output + '.json', JSON.stringify(manifest, null, 2));
console.log(
  `Matched ${draws.length}/${scene.length} city draws, ${blocks.length} mesh sections, ${atlases.length} materials.`,
);
