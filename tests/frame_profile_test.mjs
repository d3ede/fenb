import assert from 'node:assert/strict';
import fs from 'node:fs';
import {analyze} from '../tools/analyze-frame-profile.mjs';

const text=fs.readFileSync(process.argv[2],'utf8');
const report=analyze(text);
assert.equal(report.rows,101);
assert.equal(report.excluded,2);
const first=report.sets.find(s=>s.detail && s.regular);
assert.equal(first.regular.objects,72);
assert.equal(first.regular.draws,3);
assert.equal(first.regular.fans,1);
assert.equal(first.detail.hits,0);
assert.equal(first.downstream.hits,1);
assert.equal(first.downstream.misses,1);
assert.equal(first.downstream.forwarded,1);
for(const mode of [first.detail,first.downstream]){
    assert.equal(mode.api.find(x=>x.name==='SetStreamSource').calls,1);
    assert.equal(mode.api.find(x=>x.name==='indexed').calls,1);
}
assert.ok(first.detail.api.find(x=>x.name==='fan').ms>0);
assert.ok(first.detail.stages.find(x=>x.name==='effects').proxyMs>0);
assert.equal(first.detail.stages.find(x=>x.name==='effects').calls,1);
for(const [field,pattern] of [['ticks',/timeline/],['present',/accounting/],['api_fan',/accounting/],['pid',/identity/],
    ['end',/timeline/],['index',/identity/]]){
    const lines=text.split(/\r?\n/), i=lines[0].split(',').indexOf(field);
    const values=lines[2].split(',');
    values[i]=String(+values[i]+1);
    lines[2]=values.join(',');
    assert.throws(()=>analyze(lines.join('\n')),pattern);
}
console.log('PASS: frame breakdown, draw and sort counts, timing conservation, mixed PID and damaged intervals');
