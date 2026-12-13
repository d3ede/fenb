// Exact material identities only. No game artwork is embedded.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
const root=process.argv[2];
if(!root)throw Error('Usage: node tools/surface-catalog.mjs <client directory>');
const identities=new Map();
const materials=JSON.parse(fs.readFileSync(new URL('./surface-materials.json',import.meta.url),'utf8'));
const seasonal=JSON.parse(fs.readFileSync(new URL('./summer-materials.json',import.meta.url),'utf8'));
for(const item of materials){
 const {kind,reflectance,roughness}=item;
 const custom=reflectance!==undefined || roughness!==undefined;
 // 4 limits the bridge to deck UVs. 5 tracks the seasonal Flaris road swaps.
 if(![1,2,3,4,5].includes(kind) || (custom && ![reflectance,roughness].every(v=>Number.isInteger(v)&&v>=1&&v<=100)))
  throw Error('Invalid surface response: '+item.file);
 let response=custom?[kind,reflectance,roughness].join(', '):String(kind);
 if(kind===5){
  const swap=seasonal.find(a=>a.file===item.file && a.sourceHash===item.sourceHash && a.kind===6);
  const summer=swap && materials.find(a=>a.file===swap.summer && a.sourceHash===swap.summerHash && a.kind===1);
  if(!summer || !custom)throw Error('Missing seasonal paving response: '+item.file);
  response+=', '+(summer.reflectance??55)+', '+(summer.roughness??80);
 }
 function register(hash) {
  if(!/^[a-f0-9]{64}$/.test(hash) || (identities.has(hash) && identities.get(hash)!==response))
   throw Error('Invalid or conflicting surface identity: '+item.file);
  identities.set(hash,response);
 }
 const data=fs.readFileSync(path.join(root,item.file));
 if(crypto.createHash('sha256').update(data).digest('hex')!==item.sourceHash)
  throw Error('Changed surface asset: '+item.file);
 if(data.toString('ascii',0,4)==='DDS '){
  const w=data.readUInt32LE(16),h=data.readUInt32LE(12),four=data.toString('ascii',84,88);
  const size=four==='DXT1'?Math.ceil(w/4)*Math.ceil(h/4)*8:/DXT[35]/.test(four)?Math.ceil(w/4)*Math.ceil(h/4)*16:w*h*data.readUInt32LE(88)/8;
  if(!size || 128+size>data.length)throw Error('Invalid surface mip: '+item.file);
  register(crypto.createHash('sha256').update(data.subarray(128,128+size)).digest('hex'));
 }else if(path.extname(item.file).toLowerCase()!=='.tga')throw Error('Unsupported surface asset: '+item.file);
 // Non-DDS artwork is identified by its verified decoded upload, never by
 // interpreting image-file bytes as a DDS header or hashing a misleading prefix.
 register(item.sha256);
}
let out='#pragma once\nstruct SurfaceIdentity { unsigned char hash[32]; unsigned kind; unsigned char reflectance=0, roughness=0, summerReflectance=0, summerRoughness=0; };\ninline constexpr SurfaceIdentity SurfaceIdentities[] = {\n';
for(const [hash,response] of identities)
 out+='{ {'+hash.match(/../g).map(v=>'0x'+v).join(',')+'}, '+response+' },\n';
fs.writeFileSync('src/generated/surface_catalog.hpp',out+'};\n');
console.log('Generated '+identities.size+' surface identities');
