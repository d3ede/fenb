// Usage: node tools/analyze-pose-profile.mjs FENB.log [output-directory]
// Extract the most recent activation only. Never copy unrelated game log lines.
import fs from 'node:fs';
import path from 'node:path';
import {pathToFileURL} from 'node:url';

const columns = ('pid start step mode index focused hz end objects queued jobs hits repeats fallback checked '+
    'paletteHits paletteMisses hitSamples missSamples directSamples copiedBytes '+
    'snapshot submit owner wait lookup copy native paletteHit paletteMiss paletteDirect').split(' ');
const order = 'NCWPFFPWCN';
const sum = (rows,key) => rows.reduce((v,r)=>v+r[key],0);
const ratio = (a,b) => b ? a/b : null;

function summarize(rows) {
    const n=rows.length, hz=rows[0].hz;
    const intervals=rows.filter(r=>r.index>0).map(r=>r.ms).sort((a,b)=>a-b);
    const pct=(x,p)=>x[Math.ceil(p*x.length)-1];
    const mean=k=>sum(rows,k)/n;
    const ns=(ticks,samples)=>ratio(1e9*sum(rows,ticks),hz*sum(rows,samples));
    const metrics={};
    for(const k of ['snapshot','submit','owner','wait','lookup','copy','native']){
        const sorted=rows.map(r=>r[k]*1000/hz).sort((a,b)=>a-b);
        metrics[k]={mean:mean(k)*1000/hz,p95:pct(sorted,.95),p99:pct(sorted,.99),max:sorted.at(-1)};
    }
    const hit=ns('paletteHit','hitSamples'),miss=ns('paletteMiss','missSamples'),direct=ns('paletteDirect','directSamples');
    return {
        frames:n,mean_frame_ms:intervals.reduce((a,b)=>a+b,0)/intervals.length,
        p99_frame_ms:pct(intervals,.99),objects:mean('objects'),queued:mean('queued'),jobs:mean('jobs'),
        hits:mean('hits'),repeats:mean('repeats'),fallback:mean('fallback'),bytes_copied:mean('copiedBytes'),
        unique_fraction:ratio(mean('hits')-mean('repeats'),mean('queued')),
        pose_hit_fraction:ratio(mean('hits'),mean('hits')+mean('fallback')),
        palette_hit_fraction:ratio(mean('paletteHits'),mean('paletteHits')+mean('paletteMisses')),
        palette_hits:mean('paletteHits'),palette_misses:mean('paletteMisses'),
        palette_sample_ns:{hit,miss,direct},owner_stage_ms:metrics
    };
}

export function analyze(text) {
    const blocks=[];
    for(const line of text.split(/\r?\n/)){
        if(!line.startsWith('FENB_POSE,'))continue;
        const values=line.split(',').slice(1);
        if(values.length!==columns.length)throw Error('Malformed profile row');
        const r={};
        for(const [i,k] of columns.entries()){
            if(k==='mode')r.mode=values[i];
            else if(/^\d+$/.test(values[i]) && Number.isSafeInteger(+values[i]))r[k]=+values[i];
            else throw Error('Invalid '+k);
        }
        if(!r.index && !r.step)blocks.length=0;
        if(!r.index)blocks.push([]);
        blocks.at(-1).push(r);
    }
    if(blocks.length!==order.length)throw Error('Incomplete profile');
    const all=blocks.flat(), first=all[0];
    for(const [i,b] of blocks.entries()){
        for(const [j,r] of b.entries()){
            if(r.step!==i || r.mode!==order[i] || r.index!==j || !r.hz || r.hz!==first.hz ||
               r.pid!==first.pid || r.start!==b[0].start || r.focused!==1 || r.checked)
                throw Error('Mixed, unfocused or invalid profile at block '+i);
            if(j) {
                r.ms=1000*(r.end-b[j-1].end)/r.hz;
                if(r.ms<=0)throw Error('Non-monotonic frame times');
            }
        }
        if((b.at(-1).end-b[0].end)/first.hz<19)throw Error('Insufficient coverage at block '+i);
    }
    const modes={};
    for(const m of new Set(order))modes[m]=summarize(all.filter(r=>r.mode===m));
    return {all,summary:{modes,blocks:blocks.map(b=>({mode:b[0].mode,...summarize(b)}))}};
}

if(process.argv[1] && import.meta.url===pathToFileURL(process.argv[1]).href){
    const {all,summary}=analyze(fs.readFileSync(process.argv[2],'utf8'));
    if(process.argv[3]){
        const dest=process.argv[3];
        fs.mkdirSync(dest,{recursive:true});
        fs.writeFileSync(path.join(dest,'profile.csv'),[columns,...all.map(r=>columns.map(k=>r[k]))].join('\n')+'\n');
        fs.writeFileSync(path.join(dest,'profile.json'),JSON.stringify(summary,null,2)+'\n');
    }
    console.table(Object.entries(summary.modes).map(([mode,v])=>({mode,ms:v.mean_frame_ms,
        wait:v.owner_stage_ms.wait.mean,lookup:v.owner_stage_ms.lookup.mean,queued:v.queued,
        hits:v.hits,repeats:v.repeats,palette:v.palette_hit_fraction})));
}
