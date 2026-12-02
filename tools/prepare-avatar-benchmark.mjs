// Prepare local, highest-detail player assets for the offline DX9 benchmark.
import fs from 'node:fs';
import path from 'node:path';
import {pathToFileURL} from 'node:url';
import {createHash} from 'node:crypto';

const [, , modelDir, decoder, shaderPath, output] = process.argv;
if (!output)
  throw Error('Expected Model directory, FlyForge model.mjs, captured skinning shader and output file');
const {parseCHR, parseANI, parseO3D} = await import(pathToFileURL(path.resolve(decoder)).href);
const chunks = [];
const atlas = new Map();
const manifest = new Map();
function file(relative) {
  const bytes = fs.readFileSync(path.join(modelDir, relative));
  manifest.set(relative, createHash('sha256').update(bytes).digest('hex'));
  return bytes;
}
function uint(n) {
  const b = Buffer.alloc(4);
  b.writeUInt32LE(n);
  chunks.push(b);
}
function floats(values) {
  chunks.push(Buffer.from(new Float32Array(values).buffer));
}
function words(values) {
  chunks.push(Buffer.from(new Uint16Array(values).buffer));
}
function blob(bytes) {
  uint(bytes.length);
  chunks.push(bytes);
}
const shader = fs.readFileSync(shaderPath);
if (
  createHash('sha256').update(shader).digest('hex') !==
  '790e63b27fe4c0b5231f0ed3736dbaf5710b10ab3e032ca04c3826fbb4e65028'
)
  throw Error('Expected the verified 44-byte skin declaration shader from the city capture');
uint(0x41565432);
blob(shader);
const outfits = [
  ['Acr01', 'GenStand', 'Angel'],
  ['Mer03', 'AtkStand-01', 'Ancient'],
  ['Mag02', 'GenWalk', 'Bloody'],
  ['Ass04', 'GenStand', 'Behemoth'],
];
uint(2 * outfits.length);
for (const sex of ['male', 'female']) {
  const rig = parseCHR(file('mvr_' + sex + '.chr'));
  for (const [outfit, motion, sword] of outfits) {
    const clip = parseANI(file('mvr_' + sex + '_' + motion + '.ani'));
    if (clip.bones.length !== rig.bones.length) throw Error('Incompatible skeleton');
    uint(rig.bones.length);
    uint(clip.frameCount);
    if (clip.attributes.length !== clip.frameCount || !Number.isFinite(clip.interpolation))
      throw Error('Invalid animation attributes');
    floats([clip.interpolation]);
    for (const attr of clip.attributes) {
      uint(attr.flags >>> 0);
      uint(attr.sound >>> 0);
      floats([attr.key]);
    }
    for (const [i, bone] of clip.bones.entries()) {
      if (bone.parent !== rig.bones[i].parent || bone.parent >= i) throw Error('Incompatible joint order');
      uint(bone.parent + 1);
      floats(rig.bones[i].inverse);
      uint(bone.frames ? 1 : 0);
      floats(bone.frames || bone.matrix);
    }
    const items = [
      'Part_' + sex + 'Head01',
      'Part_' + sex + 'CloakHero01',
      ...['Upper', 'Hand', 'Foot', 'Cap'].map((slot) => 'Part_' + sex[0] + outfit + slot),
      'Item_WeaSwo' + sword,
    ];
    const blocks = [];
    let bodyRadius = 0;
    let attachmentReach = 0;
    for (const name of items) {
      const weapon = name.startsWith('Item_');
      const model = parseO3D(file(name + '.o3d'));
      const extent = Math.hypot(...[0, 1, 2].map((j) =>
        Math.max(Math.abs(model.bounds[j]), Math.abs(model.bounds[j + 3]))));
      if (weapon) attachmentReach = Math.max(attachmentReach, extent);
      else bodyRadius = Math.max(bodyRadius, extent);
      for (const mesh of model.meshes) {
        if (mesh.parent !== -1 && mesh.parentType !== 2) throw Error('Unsupported mesh hierarchy: ' + name);
        for (const group of mesh.groups) {
          const texture = mesh.textures[group.material];
          if (!texture || texture !== path.basename(texture)) throw Error('Missing local material: ' + name);
          if (!atlas.has(texture)) atlas.set(texture, atlas.size);
          const vertices = [];
          for (let i = 0; i < mesh.positions.length / 3; i++) {
            const b = Buffer.alloc(mesh.type === 1 ? 44 : 32);
            let pos = 0;
            const write = (a) => {
              for (const v of a) {
                b.writeFloatLE(v, pos);
                pos += 4;
              }
            };
            write(mesh.positions.slice(3 * i, 3 * i + 3));
            if (mesh.type === 1) {
              write(mesh.weights.slice(3 * i, 3 * i + 2));
              for (const j of mesh.joints.slice(3 * i, 3 * i + 2)) {
                b.writeUInt16LE(j, pos);
                pos += 2;
              }
            }
            write(mesh.normals.slice(3 * i, 3 * i + 3));
            write(mesh.uvs.slice(2 * i, 2 * i + 2));
            vertices.push(b);
          }
          const parent = weapon ? rig.bones.findIndex((b) => /r hand$/i.test(b.name)) : mesh.parent;
          if (weapon && parent < 0) throw Error('Missing weapon attachment');
          const palette = group.palette.length ? group.palette : mesh.palette;
          if (mesh.type === 1 && (!palette.length || palette.length > 28)) throw Error('Unsupported palette');
          if (palette.some((j) => j < 0 || j >= rig.bones.length)) throw Error('Invalid mesh palette');
          blocks.push({
            skinned: mesh.type === 1,
            parent,
            local: mesh.matrix,
            attachment: weapon ? rig.attachments.rightHand : null,
            texture: atlas.get(texture),
            palette,
            vertices: Buffer.concat(vertices),
            indices: mesh.indices.slice(group.start, group.start + group.count),
          });
        }
      }
    }
    floats([bodyRadius + attachmentReach]);
    uint(blocks.length);
    for (const b of blocks) {
      uint(+b.skinned);
      uint(b.parent + 1);
      floats(b.local);
      uint(b.attachment ? 1 : 0);
      if (b.attachment) floats(b.attachment);
      uint(b.texture);
      uint(b.palette.length);
      b.palette.forEach(uint);
      blob(b.vertices);
      uint(b.indices.length);
      words(b.indices);
    }
  }
}
uint(atlas.size);
for (const texture of atlas.keys()) blob(file(path.join('Texture', texture)));
fs.writeFileSync(output, Buffer.concat(chunks));
fs.writeFileSync(
  output + '.json',
  JSON.stringify({outfits, textures: atlas.size, files: Object.fromEntries(manifest)}, null, 2),
);
console.log(`Prepared eight dressed player variants with ${atlas.size} original textures.`);
