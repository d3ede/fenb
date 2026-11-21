import fs from 'node:fs';

const varieties = ['narrow', 'round', 'blossom', 'red', 'blue'];
const size = 128, levels = 8;
const mipSize = level => Math.max(1, size >> (level + 2)) ** 2 * 16;
const ddsSize = 128 + Array.from({length: levels}, (_, level) => mipSize(level)).reduce((sum, size) => sum + size, 0);
const output = process.argv[2] ?? new URL('../src/generated/bush_varieties.hpp', import.meta.url);

let header = '// Generated from the authored DDS textures in assets/undergrowth.\n#pragma once\n#include <cstdint>\n\n';
header += 'namespace bush_art {\n';
header += `inline constexpr std::uint64_t Textures[${varieties.length}][${ddsSize / 8}] = {\n`;
for (const variety of varieties) {
  const file = new URL(`../assets/undergrowth/${variety}.dds`, import.meta.url);
  const dds = fs.readFileSync(file);
  if (dds.length !== ddsSize || dds.toString('ascii', 0, 4) !== 'DDS ' ||
      dds.readUInt32LE(4) !== 124 || dds.readUInt32LE(12) !== size || dds.readUInt32LE(16) !== size ||
      dds.readUInt32LE(28) !== levels || dds.readUInt32LE(76) !== 32 ||
      dds.toString('ascii', 84, 88) !== 'DXT5') {
    throw new Error(`Expected a 128×128 BC3 texture with 8 mips in ${variety}.dds`);
  }
  header += `{ // ${variety}.dds\n`;
  for (let offset = 0; offset < dds.length; offset += 64) {
    const words = [];
    for (let word = offset; word < Math.min(offset + 64, dds.length); word += 8)
      words.push('0x' + dds.readBigUInt64LE(word).toString(16).padStart(16, '0') + 'ull');
    header += words.join(',') + ',\n';
  }
  header += '},\n';
}
header += '};\n}\n';
if (!fs.existsSync(output) || fs.readFileSync(output, 'utf8') !== header)
  fs.writeFileSync(output, header);
console.log(`Embedded ${varieties.length} authored undergrowth textures.`);
