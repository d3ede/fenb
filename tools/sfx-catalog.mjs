// Exact material identities only; no client textures or geometry are embedded.
import fs from 'node:fs';import crypto from 'node:crypto';import path from 'node:path';
import {elementalLayers} from './elemental-layers.mjs';
const root=process.argv[2];if(!root)throw Error('Usage: node tools/sfx-catalog.mjs <client directory>');
// Bright BC1 endpoints give a stable hue across the animated glow frames.
// Store only a tint and the upper-tier tag, never the source pixels.
function glow(b,file) {
 if(b.toString('ascii',84,88)!=='DXT1')throw Error('Expected BC1 aura: '+file);
 const rgb=[0,0,0];
 const end=128+Math.ceil(b.readUInt32LE(16)/4)*Math.ceil(b.readUInt32LE(12)/4)*8;
 for(let offset=128;offset<end;offset+=8)for(const at of [offset,offset+2]){
  const word=b.readUInt16LE(at);
  const c=[(word>>11)/31,((word>>5)&63)/63,(word&31)/31];
  for(let i=0;i<3;i++)rgb[i]+=c[i]*Math.max(...c);
 }
 const peak=Math.max(...rgb)||1;
 const tier=Number(file.match(/(\d\d)advUL\.dds$/i)?.[1]||0);
 return [tier,...rgb.map(v=>Math.round(v*255/peak))].reduce((a,v)=>a*256+v,0);
}
// These layers belong to the client's elemental fly_wfx families. They
// retain ordinary particle shading. Do not tag shared sparks or white dots.
const arcane = new Set([
 'red_center_lv3','fire_buff_red_1','fire_buff_red_2','fire_buff_red_3',
 'red_buff_1','red_buff_2','red_buff_3','sk_bg_red_cir','red_left_line',
 'blue_center_lv3','blue_dot_up','blue_ring','green_center_lv3','green_dot_up',
 'green_line_th','ground_center_lv3','ground_line2','yellow_center_lv3',
 'yellow_electronic_1','yellow_electronic_2','yellow_electronic_3',
 'yellow_electro_1','yellow_electro_2','yellow_electro_3','yellow_electro_4'
].map(name=>'fly_sfx_'+name+'.dds'));
for(const name of ['fire','blue','green','ground','yellow'])
 arcane.add('fly_weapon_two_fx_'+name+'_color_sec.dds');
const identities=new Map();
const {gear,other,entries}=elementalLayers(path.join(root,'SFX'));
// These layers use the normal particle shader but need the same grading
// and antialiasing as the rest of the world. Do not recolor their emitters.
const graded=new Set([
 // Both sparkle layers belong to dropped items, regardless of item model.
 'sfx_genitemshine01-1','sfx_genitemshine01-2',
 'sfx_block01','sfx_block02','sfx_block03',
 'sfx_hitcritical01-1','sfx_hitcritical01-2','sfx_hitcritical01-3',
 'sfx_sklbillgvurtialbold12','sfx_sklvagovercutter01-4'
].map(name=>name+'.dds'));
// Only an unambiguous layer can identify the rest of a model. The regular
// hand glow also borrows three textures from unrelated spells.
const gradedModels=new Set(['sfx_gendmgmelee01-2.dds','sfx_sklblddblarmpen01.dds',
 'obj_genlight01_balck.dds','obj_genlight01_balck02.dds']);
for(const color of ['black','gold','green','purple','red','white'])
 gradedModels.add('sfx_skljstsupescape01_'+color+'.dds');
const hand=new Set(['obj_genlight01.dds','sfx_npcranmagicblue01-1.dds','sfx_skljstsupescape01.dds']);
const grading=new Map();
// A single upload can have multiple names. Any use outside weapon effects
// keeps that upload eligible for skill processing, including decoded copies.
const shared=new Set();
for(const item of JSON.parse(fs.readFileSync(new URL('./sfx-materials.json',import.meta.url),'utf8'))) {
 // Only the neutral refinement layers take the weapon color override.
 // Colored weapon auras (10) keep the aura shader, ribbons (9) the particle shader.
 const name=path.basename(item.file).toLowerCase();
 const neutral=/^fly_weaponfx_white_color_(1|sec)\.dds$/.test(name);
 const elemental=/^(fly_weaponfx_(elect|fire|green|ground|water|wind|yellow)_color_|sfx_item(earth|fire|water|wind))/.test(name);
 const kind=item.kind===1&&arcane.has(name)?9:
            item.kind===6&&neutral?8:item.kind===6&&elemental?10:item.kind;
 const b=fs.readFileSync(path.join(root,item.file));
 if(crypto.createHash('sha256').update(b).digest('hex')!==item.rawHash)throw Error('Changed source asset: '+item.file);
 const tag=kind>=7?kind+', 0x'+glow(b,item.file).toString(16):kind;
 function identify(hash) {
  identities.set(hash,tag);
  if(gradedModels.has(name))grading.set(hash,'SfxGradedModel');
  else if(graded.has(name))grading.set(hash,'SfxGradedLayer');
  else if(hand.has(name))grading.set(hash,'SfxHandLayer');
  if(other.has(name))shared.add(hash);
  if(gear.has(name)&&!entries.has(hash))entries.set(hash,false);
 }
 identify(item.sha256);
 if(b.toString('ascii',0,4)==='DDS '){
  const w=b.readUInt32LE(16),h=b.readUInt32LE(12),four=b.toString('ascii',84,88);
  const count=four==='DXT1'?Math.ceil(w/4)*Math.ceil(h/4)*8:/DXT[35]/.test(four)?Math.ceil(w/4)*Math.ceil(h/4)*16:w*h*b.readUInt32LE(88)/8;
  if(count>0&&128+count<=b.length)identify(crypto.createHash('sha256').update(b.subarray(128,128+count)).digest('hex'));
 }
}
// Keep the ordinary shader and light classification. Some exclusive marks
// have no styling entry and must stay native even on the additive fallback.
for(const [hash,mixed] of entries) {
 if(mixed||shared.has(hash))continue;
 const tag=identities.get(hash);
 if(tag===1||tag===2||tag===undefined)identities.set(hash,'SfxWeaponLayer | '+(tag??0));
}
for(const [hash,flag] of grading) {
 const tag=identities.get(hash);
 if(tag!==1)throw Error('Unexpected particle shader for '+hash);
 identities.set(hash,flag+' | '+tag);
}
let out=`#pragma once
inline constexpr unsigned SfxWeaponLayer = 0x100u;
inline constexpr unsigned SfxGradedLayer = 0x200u;
inline constexpr unsigned SfxGradedModel = 0x400u;
inline constexpr unsigned SfxHandLayer = 0x800u;
struct SfxIdentity { unsigned char hash[32]; unsigned kind; unsigned glow=0; };
inline constexpr SfxIdentity SfxIdentities[] = {
`;
for(const [hash,kind] of [...identities].sort((a,b)=>a[0].localeCompare(b[0])))
 out+='{ {'+hash.match(/../g).map(x=>'0x'+x).join(',')+'}, '+kind+' },\n';
fs.writeFileSync('src/generated/sfx_catalog.hpp',out+'};\n');
console.log('Generated '+identities.size+' SFX upload identities');
