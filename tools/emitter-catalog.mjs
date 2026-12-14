// Exact first-mip identity of emissive world materials. Never classify HUD or arbitrary bright objects.
import fs from 'node:fs';import path from 'node:path';import crypto from 'node:crypto';
const root=process.argv[2];if(!root)throw Error('Usage: node tools/emitter-catalog.mjs <client directory>');
// The rigid post and its three shades use separate materials from the translucent beam.
const darkonFixtures=[
 'Model/Texture/Obj_MaDaPrLightSmall-01.dds',
 'Model/Texture/Obj_MaDaPrLightSmall-01C.dds',
 'Model/Texture/Obj_MaDaPrLightSmall-02.dds'];
// The single and twin Flaris posts share the body texture. The wall bracket has its own.
const flarisPost='Model/Texture/Obj_MaFIPrLa02-01.dds';
const flarisWall='Model/Texture/Obj_MaFlPrLa03-01.dds';
const fixture=file=>darkonFixtures.includes(file)?1:file===flarisPost?2:file===flarisWall?3:0;
const files=[...darkonFixtures,flarisPost,flarisWall,
 'Model/Texture/Obj_MaFlRe01-light.dds','Model/Texture/Obj_MaFlHo01-light.dds','Model/Texture/Obj_MaFlCi001-light.dds',
 'Model/Texture/Obj_MaFlFo001-light.dds',
 // Verified unlit additive world passes: Flaris quest office, machinery and illuminated sign.
 'Model/Texture/Obj_MaFlReq-light.dds','Model/Texture/obj_MaFlPrGe01-light.dds',
 'Model/Texture/Obj_MaCoPrSkySign03-light.dds',
 // World light maps and additive lamp materials. Mixed diffuse atlases require additive blending.
 'Model/Texture/Obj_DuDkCoPrMineLight.dds','Model/Texture/Obj_DuDkCoPrSignalLamp-light.dds',
 'Model/Texture/Obj_DuDkCoPrTunnel-light.dds','Model/Texture/Obj_FlyshipCaptainbiglight.dds',
 'Model/Texture/Obj_FlyshipCaptainlight.dds','Model/Texture/Obj_FlyshipCrewlight.dds',
 'Model/Texture/Obj_FlyshipDoorlamp.dds','Model/Texture/Obj_FlyshipLamp01.dds',
 'Model/Texture/Obj_FlyshipLamp02.dds','Model/Texture/Obj_FlyshipLamp03.dds',
 'Model/Texture/Obj_FlyshipLamp04.dds','Model/Texture/obj_FlyshipYellLight01.dds',
 'Model/Texture/Obj_HerneosLight01.dds','Model/Texture/Obj_HerneosStLight01.dds',
 'Model/Texture/Obj_KalgasBossCrystalLight.dds','Model/Texture/Obj_KalgasBossEntLight.dds',
 'Model/Texture/Obj_MaDaCoOffice_light.dds','Model/Texture/Obj_MaDaCoOffice-light.dds',
 'Model/Texture/Obj_MaDaPrLightBig-light.dds','Model/Texture/Obj_MaDaPrLightSmall-light.dds',
 'Model/Texture/Obj_MaDaPrLongM01-light.dds','Model/Texture/Obj_MaDaPrMine-light.dds',
 'Model/Texture/Obj_MaDaPrSignalLamp-light.dds','Model/Texture/Obj_MaDaPrWaterLight-Light.dds',
 'Model/Texture/Obj_MaDaReq01-light.dds','Model/Texture/Obj_MaDaRestaurant-light.dds',
 'Model/Texture/Obj_MaDaStation01-light.dds','Model/Texture/Obj_MaFlAr01-light.dds',
 'Model/Texture/Obj_MaSaAr01-light.dds','Model/Texture/Obj_MaSaGe01-light.dds',
 'Model/Texture/Obj_MaSaHo01-light.dds','Model/Texture/Obj_MaSaHo02-light.dds',
 'Model/Texture/Obj_MaSaHo03-light.dds','Model/Texture/Obj_MaSaHo04-light.dds',
 'Model/Texture/Obj_MaSaHo05-light.dds','Model/Texture/Obj_MaSaHo06-light.dds',
 'Model/Texture/Obj_MaSaPrLi01-light.dds','Model/Texture/Obj_MaSaPuHouse03-light.DDS',
 'Model/Texture/Obj_MaSaReq01-light.dds','Model/Texture/Obj_MaSaRestaurant-light.dds',
 'Model/Texture/Obj_MaSuPrGateway-light.dds',
 'SFX/Texture/sfx_genlight01-1.dds','SFX/Texture/sfx_genlodelight01-1.dds',
 'SFX/Texture/sfx_light01.dds','SFX/Texture/sfx_light02.dds','SFX/Texture/obj_magiclight.dds',
 'SFX/Texture/obj_GenLight01.dds'];
const persistent=file=>file.toLowerCase().startsWith('model/') || /obj_genlight01\.dds$/i.test(file);
const mask=file=>/[-_]light\.dds$/i.test(file);
let out='#pragma once\nstruct EmitterIdentity { unsigned char hash[32]; bool persistent, mask; unsigned char fixture; };\ninline constexpr EmitterIdentity EmitterHashes[] = {\n';
const hashes=new Set(),rawHashes={};
for(const file of files){const b=fs.readFileSync(path.join(root,file));const w=b.readUInt32LE(16),h=b.readUInt32LE(12),four=b.toString('ascii',84,88);
 const size=four==='DXT1'?Math.ceil(w/4)*Math.ceil(h/4)*8:/DXT[35]/.test(four)?Math.ceil(w/4)*Math.ceil(h/4)*16:w*h*b.readUInt32LE(88)/8;
 const hash=crypto.createHash('sha256').update(b.subarray(128,128+size)).digest('hex');rawHashes[file.toLowerCase()]=hash;if(hashes.has(hash))continue;hashes.add(hash);
 out+='// '+file+'\n{{'+hash.match(/../g).map(x=>'0x'+x).join(',')+'},'+persistent(file)+','+mask(file)+','+fixture(file)+'},\n';
}
for(const item of JSON.parse(fs.readFileSync(new URL('./emitter-decoded.json',import.meta.url),'utf8'))){
 if(rawHashes[item.file.toLowerCase()]!==item.rawHash||hashes.has(item.sha256))continue;
 hashes.add(item.sha256);out+='// '+item.file+' (D3DX ARGB8 upload)\n{{'+item.sha256.match(/../g).map(x=>'0x'+x).join(',')+'},'+persistent(item.file)+','+mask(item.file)+','+fixture(item.file)+'},\n';
}
fs.writeFileSync('src/generated/emitter_catalog.hpp',out+'};\n');console.log('Generated '+hashes.size+' exact emissive-material identities');
out='#pragma once\ninline constexpr unsigned char FoliageHashes[][32] = {\n';const seen=new Set();
for(const file of fs.readdirSync(path.join(root,'Model/Texture')).sort().filter(n=>/^obj_macoprtr\d+-\d+\.dds$/i.test(n))){
 const b=fs.readFileSync(path.join(root,'Model/Texture',file));const w=b.readUInt32LE(16),h=b.readUInt32LE(12),four=b.toString('ascii',84,88);
 const size=four==='DXT1'?Math.ceil(w/4)*Math.ceil(h/4)*8:/DXT[35]/.test(four)?Math.ceil(w/4)*Math.ceil(h/4)*16:w*h*b.readUInt32LE(88)/8;
 const hash=crypto.createHash('sha256').update(b.subarray(128,128+size)).digest('hex');if(seen.has(hash))continue;seen.add(hash);
 out+='// '+file+'\n{'+hash.match(/../g).map(x=>'0x'+x).join(',')+'},\n';
}
fs.writeFileSync('src/generated/foliage_catalog.hpp',out+'};\n');console.log('Generated '+seen.size+' common-tree material identities');
out='#pragma once\ninline constexpr unsigned char OverlayHashes[][32] = {\n';
for(const file of ['Model/Texture/ARROW1.dds','Model/Texture/etc_arrow-01.dds']){
 const b=fs.readFileSync(path.join(root,file)),w=b.readUInt32LE(16),h=b.readUInt32LE(12);
 if(b.toString('ascii',84,88)!=='DXT1')throw Error('Unexpected native marker format: '+file);
 const hash=crypto.createHash('sha256').update(b.subarray(128,128+Math.ceil(w/4)*Math.ceil(h/4)*8)).digest('hex');
 out+='// '+file+' (native 3D UI marker)\n{'+hash.match(/../g).map(x=>'0x'+x).join(',')+'},\n';
}
fs.writeFileSync('src/generated/overlay_catalog.hpp',out+'};\n');
