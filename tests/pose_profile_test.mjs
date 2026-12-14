import assert from 'node:assert/strict';
import {analyze} from '../tools/analyze-pose-profile.mjs';
const rows=[];
for(const [i,m] of [...'NCWPFFPWCN'].entries()){
    const start=24000*i;
    for(let j=0;j<=800;j++){
        rows.push(['FENB_POSE',27,start,i,m,j,1,1000,start+3000+25*j,
            100,60,3,80,25,10,0,350,150,6,2,0,200,
            1,2,3,4,5,6,7,8,9,0].join(','));
    }
}
const log=rows.join('\n');
const {summary}=analyze(log);
assert.equal(summary.modes.F.mean_frame_ms,25);
assert.equal(summary.modes.C.palette_hit_fraction,.7);
assert.equal(summary.modes.W.owner_stage_ms.wait.p99,4);
assert.equal(summary.modes.P.unique_fraction,55/60);
assert.throws(()=>analyze(rows.slice(0,-800).join('\n')),/coverage/);
assert.throws(()=>analyze(log.replace('N,1,1','N,1,0')),/unfocused/);
assert.throws(()=>analyze(log.replace('W,2,1','W,3,1')),/invalid/);
console.log('PASS: mirrored pose blocks, timings, cache ratios and invalid captures');
