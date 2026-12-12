import fs from 'node:fs';
const names=['FlyffMod_WrapDirect3D9','FlyffMod_WrapDirect3D9Ex','FlyffMod_GetUpdateInfo'];
for(const msvc of [false,true]) {
 const entries=names.map((name,index)=>`    ${name}${msvc?' = _'+name+'@4':''} @${index+1}`).join('\n');
 fs.writeFileSync(`src/fenb${msvc?'-msvc':''}.def`,'LIBRARY FENB\nEXPORTS\n'+entries+'\n');
}
