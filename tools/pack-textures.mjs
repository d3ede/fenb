import {deflateSync, inflateSync} from 'node:zlib';

// Emit independent zlib streams so an upload never needs to decode a whole
// atlas collection. Pack into little-endian words to keep C++ token counts low.
export function packTextures(name, images) {
  const output = [], entries = [];
  for (const [index, bytes] of images.entries()) {
    const packed = deflateSync(bytes, {level: 9});
    if (!inflateSync(packed).equals(bytes)) throw Error(`Invalid ${name} stream ${index}`);
    const words = Buffer.alloc(Math.ceil(packed.length / 8) * 8);
    packed.copy(words);
    const id = name + index;
    output.push(`inline constexpr std::uint64_t ${id}[] = {`);
    for (let offset = 0; offset < words.length; offset += 64) {
      const line = [];
      for (let pos = offset; pos < Math.min(offset + 64, words.length); pos += 8)
        line.push('0x' + words.readBigUInt64LE(pos).toString(16).padStart(16, '0') + 'ull');
      output.push(line.join(',') + ',');
    }
    output.push('};');
    entries.push(`{${id},${packed.length},${bytes.length}},`);
  }
  output.push(`inline constexpr PackedTexture ${name}[] = {`, ...entries, '};', '');
  return output.join('\n');
}
