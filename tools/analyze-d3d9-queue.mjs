// Read tracerpt -rts XML incrementally. ETW also records unrelated processes.
// Keep only the selected client's submissions and their matching completions.
import fs from 'node:fs';
import {analyze} from './analyze-frame-profile.mjs';

const [xml,client,output,profile] = process.argv.slice(2);
const pid=Number(client);
if(!Number.isSafeInteger(pid) || pid<=0 || !xml || !output)
    throw Error('Expected trace.xml client-id output-prefix [frames.csv]');
let hz=0,tail='',thread=0;
const submits=new Map(),packets=[],presents=[],threads=new Map();
const data=(s,key)=>{
    const prefix='<Data Name="'+key+'">';
    const start=s.indexOf(prefix);
    if(start<0)throw Error('Missing ETW field '+key);
    const end=s.indexOf('</Data>',start);
    if(end<0)throw Error('Invalid ETW data');
    return s.slice(start+prefix.length,end).trim();
};
function event(s){
    if(s.includes('Name="PerfFreq"')){
        if(+data(s,'EventsLost')!==0 || +data(s,'BuffersLost')!==0)throw Error('ETW lost events');
        hz=+data(s,'PerfFreq');
        return;
    }
    const d3d=s.includes('Microsoft-Windows-D3D9');
    if(!d3d && !s.includes('Microsoft-Windows-DxgKrnl'))return;
    const id=Number(s.match(/<EventID>(\d+)<\/EventID>/)?.[1]);
    if(d3d?![1,2,3,4].includes(id):![178,180].includes(id))return;
    const who=s.match(/ProcessID="(\d+)" ThreadID="(\d+)"/);
    if(!who || (+who[1]!==pid && (d3d || id!==180)))return;
    const tid=+who[2],t=Number(s.match(/RawTime="(\d+)"/)?.[1]);
    if(!Number.isSafeInteger(t))throw Error('Expected QPC timestamps');
    if(d3d){
        if(id>=3)throw Error('Device reset during trace');
        if(thread && thread!==tid)throw Error('Multiple Present threads');
        thread=tid;
        const last=presents.at(-1);
        if(id===1){
            if(last && !last.stop)throw Error('Missing Present stop');
            presents.push({start:t,stop:0});
        }else if(last){
            if(last.stop || t<last.start)throw Error('Invalid Present interval');
            last.stop=t;
        }
        return;
    }
    // Completions can be published by the kernel on an unrelated thread.
    const key=['hContext','SubmitSequence','pQueuePacket'].map(k=>data(s,k)).join('/');
    if(id===178){
        if(submits.has(key))throw Error('Overlapping packet identity');
        const packet={start:t,tid,type:+data(s,'PacketType'),present:data(s,'bPresent')==='true',
            size:+data(s,'DmaBufferSize'),done:null};
        submits.set(key,packet);
        packets.push(packet);
        threads.set(tid,(threads.get(tid)??0)+1);
    }else if(submits.has(key)){
        const packet=submits.get(key);
        if(t<packet.start || packet.type!==+data(s,'PacketType'))throw Error('Invalid completion');
        packet.done=t;
        packet.preempted=data(s,'bPreempted')==='true';
        packet.timeout=data(s,'bTimeouted')==='true';
        submits.delete(key);
    }
}
for await(const chunk of fs.createReadStream(xml,{encoding:'utf8',highWaterMark:1024*1024})){
    const parts=(tail+chunk).split('</Event>');
    tail=parts.pop();
    if(tail.length>8*1024*1024)throw Error('Invalid event stream');
    for(const s of parts)event(s);
}
if(!tail.includes('</Events>') || !Number.isSafeInteger(hz) || hz<=0 || presents.length<3 || !packets.length)
    throw Error('Insufficient ETW coverage');
const ms=t=>1000*t/hz;
const stats=values=>{
    const v=values.filter(Number.isFinite).sort((a,b)=>a-b);
    const pct=p=>v[Math.ceil(p*v.length)-1];
    return v.length?{n:v.length,mean:v.reduce((a,b)=>a+b)/v.length,p50:pct(.50),p95:pct(.95),p99:pct(.99),max:v.at(-1)}:null;
};
let rows=[];
if(profile){
    const text=fs.readFileSync(profile,'utf8');
    const info=analyze(text);
    if(info.pid!==pid || info.tid!==thread)throw Error('Profile and ETW identity mismatch');
    const [header,...lines]=text.trim().split(/\r?\n/);
    const keys=header.split(',');
    rows=lines.map(line=>{
        const values=line.split(',');
        const field=k=>Number(values[keys.indexOf(k)]);
        if(field('hz')!==hz)throw Error('Clock mismatch');
        return {index:field('index'),end:field('end'),begin:field('end')-field('ticks'),detail:field('detail'),
            flags:field('flags'),objects:field('objectCount'),draws:field('draws'),visits:field('n_present')};
    });
}
const frames=[];
let q=0,r=0,u=0;
packets.sort((a,b)=>a.start-b.start);
// Union of observed work packet lifetimes, clipped to each interval.
// Unmatched packets at a trace boundary supply no completion timestamp.
const spans=[];
for(const p of packets){
    if(p.present || p.type!==0 || p.done===null)continue;
    const last=spans.at(-1);
    if(last && p.start<=last.end)last.end=Math.max(last.end,p.done);
    else spans.push({start:p.start,end:p.done});
}
for(let i=0;i+1<presents.length;++i){
    const {start,stop}=presents[i],next=presents[i+1].start;
    if(!stop || next<stop || next<=start)throw Error('Non-monotonic Present');
    while(q<packets.length && packets[q].start<start)++q;
    const slice=[];
    while(q<packets.length && packets[q].start<next)slice.push(packets[q++]);
    const swaps=slice.filter(p=>p.present);
    const swap=swaps.length===1?swaps[0]:null;
    const work=slice.filter(p=>p.type===0 && !p.present);
    while(u<spans.length && spans[u].end<=start)++u;
    let covered=0;
    for(let j=u;j<spans.length && spans[j].start<next;++j)
        covered+=Math.min(spans[j].end,next)-Math.max(spans[j].start,start);
    while(r<rows.length && rows[r].end<stop)++r;
    const candidate=rows[r];
    const row=candidate && candidate.begin<=start && candidate.visits===1 && !(candidate.flags&48)?candidate:null;
    // The FENB interval ends after this Present. Queue rates instead span
    // this Present start to the next and are not draw counts for row.index.
    frames.push({start,stop,intervalMs:ms(next-start),presentMs:ms(stop-start),outsideMs:ms(next-stop),
        packets:slice.length,workPackets:work.length,presentPackets:swaps.length,workInFlightMs:ms(covered),
        submitOffsetMs:swap?ms(swap.start-start):null,
        completionOffsetMs:swap?.done?ms(swap.done-stop):null,
        profileIndex:row?.index,detail:row?.detail,flags:row?.flags,objects:row?.objects,draws:row?.draws});
}
const matched=frames.filter(f=>f.profileIndex!=null);
if(profile && (!matched.length || new Set(matched.map(f=>f.profileIndex)).size!==matched.length))
    throw Error('No unique common Present boundaries');
const done=packets.filter(p=>p.done!==null);
const latency=items=>stats(items.map(p=>ms(p.done-p.start)));
const summary={pid,tid:thread,hz,frames:frames.length,matched:matched.length,threads:Object.fromEntries(threads),
    packets:packets.length,unmatched:submits.size,preempted:done.filter(p=>p.preempted).length,
    workInFlightMs:stats(frames.map(f=>f.workInFlightMs)),
    timeout:done.filter(p=>p.timeout).length,intervalMs:stats(frames.map(f=>f.intervalMs)),
    presentMs:stats(frames.map(f=>f.presentMs)),workPerInterval:stats(frames.map(f=>f.workPackets)),
    workQueueMs:latency(done.filter(p=>!p.present && p.type===0)),presentQueueMs:latency(done.filter(p=>p.present)),
    submitOffsetMs:stats(frames.map(f=>f.submitOffsetMs)),completionOffsetMs:stats(frames.map(f=>f.completionOffsetMs))};
function save(name,items){
    const fields=Object.keys(items[0]);
    const lines=items.map(x=>fields.map(k=>x[k]).join(','));
    fs.writeFileSync(output+'-'+name+'.csv',[fields.join(','),...lines].join('\n')+'\n');
}
save('intervals',frames);
save('packets',packets.map(p=>({...p,preempted:p.preempted,timeout:p.timeout})));
fs.writeFileSync(output+'-summary.json',JSON.stringify(summary,null,2)+'\n');
console.log('Present intervals',frames.length,'matched profile rows',matched.length,'packets',packets.length);
