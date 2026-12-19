// Regenerate exact material identities. No client artwork is copied or embedded.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
const root = process.argv[2]; // Optional read-only verification against the client's original files.
const hash = b => crypto.createHash('sha256').update(b).digest('hex');
const identities = new Map();
const dryBranches = new Set();
function add(digest, kind) {
  if (identities.has(digest) && identities.get(digest) !== kind)
    throw Error('Ambiguous material identity: ' + digest);
  identities.set(digest, kind);
}
const items=JSON.parse(fs.readFileSync(new URL('./grass-materials.json',import.meta.url)));
// Tree replacements and native seasonal atlases must share the same foliage exclusion.
for(const source of JSON.parse(fs.readFileSync(new URL('./trees.json',import.meta.url))).sources)
  if(source.kind==='foliage')items.push({file:'Model/Texture/'+source.file,kind:5,
    sourceHash:source.sourceSha256,decodedHash:source.decodedSha256,uploadHash:source.uploadSha256,
    variants:source.uploadVariants??[]});
for(const source of JSON.parse(fs.readFileSync(new URL('./summer-materials.json',import.meta.url))))
  if(source.kind===5)items.push({...source,kind:5});
for (const item of items) {
  if (![item.decodedHash, item.sourceHash, item.uploadHash ?? item.decodedHash].every(v => /^[a-f0-9]{64}$/.test(v)) ||
      !Number.isInteger(item.kind) || item.kind < 1 || item.kind > 8)
    throw Error('Invalid material metadata: ' + item.file);
  add(item.decodedHash, item.kind);
  if (item.uploadHash) add(item.uploadHash, item.kind);
  if (item.dryBranches) {
    if (item.kind !== 5) throw Error('Expected cutout vegetation: ' + item.file);
    for (const digest of [item.decodedHash, item.uploadHash, ...item.variants??[]])
      if (digest) dryBranches.add(digest);
  }
  for(const variant of item.variants??[]) {
    if(!/^[a-f0-9]{64}$/.test(variant))throw Error('Invalid foliage upload variant');
    add(variant,item.kind);
  }
  if (!root) continue;
  const b = fs.readFileSync(path.join(root, item.file));
  if (hash(b) !== item.sourceHash) throw Error('Changed source asset: ' + item.file);
  if (b.toString('ascii', 0, 4) === 'DDS ') {
    const w = b.readUInt32LE(16), h = b.readUInt32LE(12), four = b.toString('ascii', 84, 88);
    const size = four === 'DXT1' ? Math.ceil(w/4)*Math.ceil(h/4)*8 :
      /DXT[35]/.test(four) ? Math.ceil(w/4)*Math.ceil(h/4)*16 : w*h*b.readUInt32LE(88)/8;
    if (!size || 128+size > b.length) throw Error('Incomplete DDS: ' + item.file);
    if (hash(b.subarray(128, 128+size)) !== item.uploadHash)
      throw Error('Changed upload identity: ' + item.file);
  }
}
let out = '#pragma once\nstruct GrassIdentity { unsigned char hash[32]; unsigned kind; bool dryBranches=false; };\ninline constexpr GrassIdentity GrassIdentities[] = {\n';
for (const [digest, kind] of [...identities].sort((a,b) => a[0].localeCompare(b[0])))
  out += '{{' + digest.match(/../g).map(v => '0x'+v).join(',') + '},' + kind + (dryBranches.has(digest)?',true':'') + '},\n';
fs.writeFileSync('src/generated/grass_catalog.hpp', out + '};\n');
console.log('Generated ' + identities.size + ' exact material identities');
