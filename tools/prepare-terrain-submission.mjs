// Convert visible state runs into a submission workload. The capture has no
// index contents or unique buffer IDs. These are candidates, never a proof
// that native draws can safely be combined.
import fs from 'node:fs';

const [input,output,frame='0']=process.argv.slice(2);
if(!input || !output)throw Error('Expected frame.jsonl, output path and optional frame number');
const groups=[];
let last=null;
for(const line of fs.readFileSync(input,'utf8').split(/\r?\n/)){
    if(!line)continue;
    const r=JSON.parse(line);
    if(r.kind!=='draw'||r.frame!==Number(frame))continue;
    if(r.fvf!==0x212 || r.vs || r.ps || r.api!=='DrawIndexedPrimitive' ||
       r.primitiveType!==4 || r.primitives<1 || r.primitives>32){last=null;continue;}
    const {index,...state}=r;
    const key=JSON.stringify(state);
    if(last!==key)groups.push([]);
    groups.at(-1).push(r.primitives);
    last=key;
}
if(!groups.length)throw Error('No matching draw records');
fs.writeFileSync(output,groups.map(g=>g.join(' ')).join('\n')+'\n');
console.log(JSON.stringify({draws:groups.flat().length,groups:groups.length,
    triangles:groups.flat().reduce((x,y)=>x+y,0)}));
