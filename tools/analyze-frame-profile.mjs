import fs from 'node:fs';
import {pathToFileURL} from 'node:url';

export const stages='gap move legacy world movers updateSfx items otherUpdate followers scene gather sort objects effects signs hud fenb present'.split(' ');
const oldApis='draw fan indexed up state bind transform constants buffer target other'.split(' ');
export const apis=oldApis.concat(('SetStreamSource SetIndices SetTexture format SetRenderState SetSamplerState '+
    'SetTextureStageState SetVertexShaderConstantF lockVB unlockVB lockIB unlockIB create com').split(' '));
const sum=a=>a.reduce((x,y)=>x+y,0);
const mean=a=>sum(a)/a.length;
const pct=(sorted,p)=>sorted[Math.ceil(p*sorted.length)-1];
const asc=(a,b)=>a-b;
function group(rows,methods) {
    if(!rows.length)return null;
    const hz=rows[0].hz;
    const times=key=>rows.map(r=>1000*r[key]/hz);
    const frame=times('ticks').sort(asc);
    const low=f=>1000/mean(frame.slice(-Math.ceil(frame.length*f)));
    const avg=key=>mean(rows.map(r=>r[key]));
    const summarize=(name,key,n,dx)=>{
        const list=times(key).sort(asc);
        return {name,ms:mean(list),pct:100*mean(list)/mean(frame),p95:pct(list,.95),
            p99:pct(list,.99),calls:avg(n),...(dx?{proxyMs:mean(times(dx))}:{})};
    };
    return {frames:rows.length,seconds:sum(frame)/1000,meanMs:mean(frame),fps:1000/mean(frame),
        p50:pct(frame,.5),p95:pct(frame,.95),p99:pct(frame,.99),
        low1:low(.01),low01:low(.001),low01Count:Math.ceil(.001*rows.length),
        mainMCycles:avg('cycles')/1e6,presentMCycles:avg('presentCycles')/1e6,
        objects:avg('objectCount'),draws:avg('draws'),fans:avg('fans'),
        stages:stages.map(k=>summarize(k,k,'n_'+k,'dx_'+k)).sort((a,b)=>b.ms-a.ms),
        ...(rows[0].detail?{api:methods.map(k=>summarize(k,'api_'+k,'calls_'+k)).sort((a,b)=>b.ms-a.ms),
            lookupMs:mean(times('lookup')),lookupToLockMs:mean(times('lookupToLock')),
            hits:avg('hits'),misses:avg('misses'),forwarded:avg('forwarded'),forwardMs:mean(times('forward'))}:{})};
}
export function analyze(text) {
    const [head,...lines]=text.trim().split(/\r?\n/);
    const keys=head.split(',');
    const methods=keys.includes('api_SetStreamSource')?apis:oldApis;
    const fields=['pid','tid','hz','index','end','ticks','flags','detail','objectCount','draws','fans','cycles','presentCycles',
        'lookup','lookupToLock','hits','misses','forward','forwarded',
        ...stages.flatMap(k=>[k,'n_'+k,'dx_'+k]),...methods.flatMap(k=>['api_'+k,'calls_'+k])];
    if(!lines.length || lines.length>4096 || fields.join(',')!==head)throw Error('Missing rows or wrong schema');
    const rows=[];
    for(const line of lines){
        const values=line.split(',');
        if(values.length!==keys.length || values.some(v=>!/^\d+$/.test(v)||!Number.isSafeInteger(+v)))
            throw Error('Invalid counters');
        const r=Object.fromEntries(keys.map((k,i)=>[k,+values[i]]));
        const first=rows[0];
        if(!r.hz || !r.ticks || !r.pid || !r.tid || r.detail>(methods===oldApis?1:2) || r.index!==rows.length ||
            (first && (r.pid!==first.pid || r.tid!==first.tid || r.hz!==first.hz || r.end-rows.at(-1).end!==r.ticks)))
            throw Error('Mixed identity or broken timeline');
        if(sum(stages.map(k=>r[k]))!==r.ticks || sum(stages.map(k=>r['dx_'+k]))!==sum(methods.map(k=>r['api_'+k])))
            throw Error('Inconsistent time accounting');
        rows.push(r);
    }
    const clean=rows.filter(r=>!(r.flags&48) && r.n_present===1);
    const sets=[];
    for(const flags of new Set(clean.map(r=>r.flags))){
        const subset=clean.filter(r=>r.flags===flags);
        const light=subset.filter(r=>!r.detail).sort((a,b)=>b.ticks-a.ticks);
        const detailed=subset.filter(r=>r.detail===1);
        const regular=group(light,methods),detail=group(detailed,methods);
        const downstream=group(subset.filter(r=>r.detail===2),methods);
        const worst=light.slice(0,Math.ceil(light.length/100));
        const slow=group(worst,methods);
        const stalls=regular&&slow?slow.stages.map(s=>({name:s.name,
            extraMs:s.ms-regular.stages.find(b=>b.name===s.name).ms})).sort((a,b)=>b.extraMs-a.extraMs):[];
        sets.push({flags,foreground:!!(flags&1),effects:!!(flags&2),animation:!!(flags&4),unlock:!!(flags&8),
            regular,detail,downstream,detailDeltaMs:regular&&detail?detail.meanMs-regular.meanMs:null,slow,stalls,
            worstIndices:worst.map(r=>r.index)});
    }
    return {pid:rows[0].pid,tid:rows[0].tid,rows:rows.length,excluded:rows.length-clean.length,
        sets:sets.sort((a,b)=>(b.regular?.frames??0)-(a.regular?.frames??0))};
}
if(process.argv[1] && import.meta.url===pathToFileURL(process.argv[1]).href){
    const summary=analyze(fs.readFileSync(process.argv[2],'utf8'));
    if(process.argv[3])fs.writeFileSync(process.argv[3],JSON.stringify(summary,null,2)+'\n');
    for(const s of summary.sets){
        if(!s.regular)continue;
        console.log('flags',s.flags,'frames',s.regular.frames,'FPS',s.regular.fps,'mean ms',s.regular.meanMs,
            'draws',s.regular.draws,'objects',s.regular.objects,'detail delta ms',s.detailDeltaMs);
        console.table(s.regular.stages.map(x=>({stage:x.name,ms:x.ms,pct:x.pct,calls:x.calls,
            proxyMsInDetail:s.detail?.stages.find(y=>y.name===x.name).proxyMs})));
    }
    if(!summary.sets.some(s=>s.regular))throw Error('No usable frames');
}
