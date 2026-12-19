import fs from 'node:fs';
import path from 'node:path';
import {createHash} from 'node:crypto';

// Match ordinary and mixed weapon effects against all other SFX definitions.
export function elementalLayers(root) {
    const gear=new Set(),other=new Set();
    for(const file of fs.readdirSync(root)) {
        if(!/\.sfx$/i.test(file))continue;
        // Mixed elemental effects use a second prefix in the same catalog.
        const names=/^(?:sfx_)?fly_wfx/i.test(file)?gear:other;
        const data=fs.readFileSync(path.join(root,file)).toString('latin1');
        for(const name of data.match(/[\w.-]+\.dds/gi)??[])names.add(name.toLowerCase());
    }
    if(!gear.size)throw Error('No elemental effects found');
    const textures=path.join(root,'Texture');
    const entries=new Map();
    for(const name of gear) {
        const data=fs.readFileSync(path.join(textures,name));
        const format=data.toString('ascii',84,88);
        if(data.toString('ascii',0,4)!=='DDS '||!/^DXT[135]$/.test(format))throw Error(name);
        const size=Math.ceil(data.readUInt32LE(12)/4)*Math.ceil(data.readUInt32LE(16)/4)*(format==='DXT1'?8:16);
        if(!size||128+size>data.length)throw Error(name);
        const hash=createHash('sha256').update(data.subarray(128,128+size)).digest('hex');
        entries.set(hash,other.has(name)||entries.get(hash)===true);
    }
    return {gear,other,entries};
}
