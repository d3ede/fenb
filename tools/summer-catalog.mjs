// Only verified seasonal Flaris atlases; native client artwork stays outside the module.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
const assets=JSON.parse(fs.readFileSync(new URL('./summer-materials.json',import.meta.url)));
const identities=new Map();
for(const [index,a] of assets.entries()) {
  if(![a.sourceHash,a.uploadHash,a.decodedHash,a.summerHash].every(h=>/^[a-f0-9]{64}$/.test(h)) ||
     ![1,5,6].includes(a.kind) || !/^(World|Model)\/Texture\/[\w.-]+\.dds$/.test(a.summer)) throw Error('Invalid summer mapping');
  for(const hash of [a.uploadHash,a.decodedHash]) {
    if(identities.has(hash))throw Error('Ambiguous seasonal identity');
    identities.set(hash,index);
  }
  if(process.argv[2])for(const [file,expected] of [[a.file,a.sourceHash],[a.summer,a.summerHash]])
    if(crypto.createHash('sha256').update(fs.readFileSync(path.join(process.argv[2],file))).digest('hex')!==expected)
      throw Error('Changed native asset: '+file);
}
let out='#pragma once\nstruct SummerAsset { const wchar_t *file; unsigned width,height,kind; };\ninline constexpr SummerAsset SummerAssets[]={\n';
for(const a of assets)out+=`{L"${a.summer}",${a.width},${a.height},${a.kind}},\n`;
out+='};\nstruct SummerIdentity { unsigned char hash[32]; unsigned asset; };\ninline constexpr SummerIdentity SummerIdentities[]={\n';
for(const [hash,index] of [...identities].sort((a,b)=>a[0].localeCompare(b[0])))
  out+='{{'+hash.match(/../g).map(v=>'0x'+v).join(',')+'},'+index+'},\n';
fs.writeFileSync('src/generated/summer_catalog.hpp',out+'};\n');
console.log(`Generated ${assets.length} seasonal summer mappings`);
