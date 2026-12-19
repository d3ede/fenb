import fs from 'node:fs';
import {packTextures} from './pack-textures.mjs';

const styles = ['banks', 'veil', 'broken'];
const tints = ['cool', 'neutral', 'warm'];
const size = 256, levels = 9;
const output = new URL('../src/generated/terrain_cloud_art.hpp', import.meta.url);
const mipBytes = Array.from({length: levels}, (_, level) => Math.max(1, size >> (level + 2)) ** 2 * 8);
const textureBytes = mipBytes.reduce((sum, bytes) => sum + bytes, 0);

function readTexture(style, tint) {
  const name = `${style}-${tint}.dds`;
  const bytes = fs.readFileSync(new URL('../assets/clouds/' + name, import.meta.url));
  if (bytes.length !== 128 + textureBytes || bytes.toString('ascii', 0, 4) !== 'DDS ' ||
      bytes.readUInt32LE(4) !== 124 || bytes.readUInt32LE(12) !== size || bytes.readUInt32LE(16) !== size ||
      bytes.readUInt32LE(28) !== levels || bytes.readUInt32LE(76) !== 32 ||
      bytes.toString('ascii', 84, 88) !== 'DXT1')
    throw new Error('Expected the native 256×256 BC1 mip chain in ' + name);
  const blocks = bytes.subarray(128);
  for (let offset = 0; offset < blocks.length; offset += 8) {
    if (blocks.readUInt16LE(offset) > blocks.readUInt16LE(offset + 2))
      continue;
    // BC1 uses index 3 as transparent when the endpoints are ordered this way.
    const selectors = blocks.readUInt32LE(offset + 4);
    if ((selectors & (selectors >>> 1) & 0x55555555) !== 0)
      throw new Error('Expected fully opaque cloud art in ' + name);
  }
  return blocks;
}

let header = '// Generated from assets/clouds by tools/generate-cloud-texture.mjs.\n#pragma once\n#include <packed_texture.hpp>\n';
header += 'namespace terrain_cloud_art {\n';
header += `inline constexpr unsigned Size = ${size}, Levels = ${levels}, StyleCount = ${styles.length}, TintCount = ${tints.length};\n`;
const images = styles.flatMap(style => tints.map(tint => readTexture(style, tint)));
header += packTextures('Data', images) + '}\n';
if (!fs.existsSync(output) || fs.readFileSync(output, 'utf8') !== header) {
  const temporary = new URL(output.href + '.tmp.' + process.pid);
  fs.writeFileSync(temporary, header);
  fs.renameSync(temporary, output);
}
console.log(`Embedded ${styles.length * tints.length} cloud textures (${size}×${size}, ${levels} opaque BC1 mips each).`);
