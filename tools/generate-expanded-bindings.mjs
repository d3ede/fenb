import fs from 'node:fs';
import {createHash} from 'node:crypto';

// The second December layout adds four bytes to CWorld and the early
// CMover members, eight to later CMover members. Only change the reviewed
// instruction operands, never every occurrence of a displacement.
const source = fs.readFileSync('src/generated/native_bindings.hpp', 'utf8');
// Byte positions below are relative to the normalized base catalog, not
// client addresses. Recheck them whenever the base generator moves a probe.
const digest = createHash('sha256').update(source.replaceAll('\r\n','\n')).digest('hex');
if (digest !== '7675dd6218e4885c1d0c0dbed1d706599e02c1ef84abf00505a58a018b13f8ea')
    throw Error('Base ABI catalog changed. Review expanded layout displacements before regenerating.');
const specs = [...source.matchAll(/\{(0x\w+),Kind::(\w+),(\d+),(\d+),"([^"]*)",/g)]
    .map(([,id,kind,,offset,probe], index) => ({id:Number(id), index, kind, offset:+offset, probe, bytes:probe.split(' ')}));
const checks = [...source.matchAll(/\{(\d+),(\d+),(\d+),(true|false)\}/g)]
    .map(([,src,at]) => ({source:specs[+src], offset:+at, original:+at}));
const spec = id => specs.find(s=>s.id===id);
const hex = n => n.toString(16).padStart(2,'0');

// Reference ID, byte positions of +4 displacements, positions of +8 displacements.
const fields = [
    [0xd5e00, [124], []],
    [0xda813, [99], []],
    [0x1400db, [89], []],
    [0x140892, [28], []],
    [0x140982, [61], []],
    [0x1409f3, [49], []],
    [0x1506c0, [56], []],
    [0x151330, [72], []],
    [0x151a08, [73], []],
    [0x151a6b, [69], []],
    [0x151ac1, [77], []],
    [0x151add, [49], []],
    [0x307e20, [], [43,71]],
    [0x309330, [7], [35]],
    [0x30946e, [], [12]],
    [0x309670, [40,62], []],
    [0x3098d0, [87], [119]],
    [0x30991b, [12], [44,119]],
    [0x309920, [7], [39,114]],
    [0x309922, [5], [37,112]],
    [0x3099b0, [69,112], [1,12]],
    [0x3099ca, [43,86], []],
    [0x309ac6, [12,23,67], [54]],
    [0x309ad8, [5,49], [36]],
    [0x309c48, [], [18,29]],
    [0x309f51, [], [18]],
    [0x309fbe, [39,61,90,124], [26,33,75,110]],
    [0x309fcd, [24,46,75,109], [11,18,60,95]],
    [0x30a5d6, [], [35,45,62,80,110]],
    [0x30a62b, [81], [25,96,114]],
    [0x30a658, [36], [51,69]],
    [0x30a78b, [], [10,23,34,51]],
    [0x30a7ac, [], [1,18]],
    [0x30a7e0, [], [47,60,96,104,117]],
    [0x30a98a, [], [72,90,104,112]],
    [0x30aa3a, [], [1,86,99]],
    [0x30aa60, [], [48,61,97,105,118]],
    [0x30abf1, [], [5,72,90,98,106,114]],
    [0x30ac8e, [], [2,10,56,81,93,101]],
    [0x30aca2, [], [36,61,73,81,117,123]],
    [0x30ad2c, [], [2,10,39,47,77,92]],
    [0x30ad55, [], [6,36,51]],
    [0x310320, [], [117]],
    [0x310540, [], [75,97]],
    [0x3132b0, [], [38,51,65,71]],
    [0x313c90, [108], [38,47,53,65]],
    [0x31e1c0, [71,104], [21,36,55,65,98]],
    [0x323ee0, [108], []],
    [0x339ae0, [66], [85]],
    [0x341237, [74,95], []],
    [0x3413a0, [89], []],
    [0x341630, [89], []],
    [0x34485e, [76,83,89], []],
    [0x344c40, [57], []],
    [0x344f20, [63], []],
    [0x357e18, [120,127], []],
    [0x3897ef, [95], []],
    [0x3897f7, [87], []],
    [0x38fc90, [56], []],
    [0x38fd12, [37,100,109,118,121], []],
    [0x38fe1d, [63], []],
    [0x38fe70, [49,84], []],
    [0x38ff5d, [88,104,107], []],
    [0x38ff64, [81,97,100], []],
    [0x3bdd40, [], [80]],
    [0x3cc540, [51], []],
    [0x3d0cbc, [], [104,122]],
    [0x3d0cce, [], [86,104,120]],
    [0x3d1350, [], [109,123]],
    [0x3d1362, [], [91,105,121]],
    [0x3d2610, [71], [55,87]],
    [0x3d2b00, [44], [66]],
    [0x7b9bbc, [31,54,60], [67,73,83,93,103,113,123]],
    [0x7b9ca0, [], [6,52,77,89,97]],
    [0x841ccc, [], [46,55,93,119]],
    [0x847aa8, [22,35], []],
    [0x86bd9d, [71], []],
    [0x926844, [87], []],
];
for (const [id, early, late] of fields) {
    const {bytes} = spec(id);
    for (const [positions,delta] of [[early,4],[late,8]]) for (const at of positions) {
        const value = parseInt(bytes[at],16)+delta;
        if (!Number.isInteger(value)) throw Error('Invalid field in '+hex(id));
        bytes[at] = hex(value & 255);
        if (value>255) bytes[at+1] = hex(parseInt(bytes[at+1],16)+1);
    }
}

// Adjust every relationship after an instruction changes length. Never
// silently discard a checked callee or data reference when shortening a probe.
function replace(id, at, before, after) {
    const s = spec(id), old = before.split(' '), next = after.split(' ');
    if (s.bytes.slice(at,at+old.length).join(' ')!==before || at<s.offset)
        throw Error('Unexpected base instructions in '+hex(id));
    s.bytes.splice(at,old.length,...next);
    for (const c of checks.filter(c=>c.source===s && c.offset>=at)) {
        if (c.offset<at+old.length) throw Error('Overlapping ABI check');
        c.offset+=next.length-old.length;
    }
}
replace(0x3096ce,69,'38 ca','78 04 ca');
replace(0x388620,74,'38 02','78 04 02');
replace(0x86c12c,67,'51','8b ce e8 ?? ?? ?? ?? 85 c0 0f 85 ?? ?? ?? ?? 51');
replace(0x309ad8,119,'2c fe ff ff','28 fe ff ff'); // Local stack slot.
spec(0x847aa8).bytes[6]='08';
spec(0x9b0e8c).bytes.splice(0,7,...'45 cc 66 0f d6 45 d8'.split(' '));

// Stop at the end of Process instead of matching alignment and the next
// function. The counter and camera slot have different code after these spans.
for (const [id,end] of [[0x30a78b,82],[0x30a7ac,49],[0x309c48,33],[0x847aa8,73]])
    spec(id).bytes.length=end;

const output = ['// Generated by tools/generate-expanded-bindings.mjs.','#pragma once',
    '#include "native_bindings.hpp"','#include <array>','namespace native_binding::expanded {',
    'inline constexpr auto specs=[] {','    auto result=std::to_array(catalog::specs);'];
for (const s of specs) {
    if (s.bytes.join(' ')===s.probe) continue;
    output.push('    static_assert(catalog::specs['+s.index+'].reference==0x'+hex(s.id)+');',
        '    result['+s.index+'].probe="'+s.bytes.join(' ')+'";');
}
output.push('    return result;','}();','inline constexpr auto checks=[] {','    auto result=std::to_array(catalog::checks);');
for (const [index,c] of checks.entries()) {
    if (c.source.bytes.slice(c.offset,c.offset+4).join(' ')!=='?? ?? ?? ??')
        throw Error('Missing checked operand in '+hex(c.source.id)+' at '+c.offset);
    if (c.offset!==c.original) {
        output.push('    static_assert(catalog::checks['+index+'].source=='+c.source.index+' && catalog::checks['+index+'].offset=='+c.original+');',
                    '    result['+index+'].offset='+c.offset+';');
    }
}
output.push('    return result;','}();');

// Only the reviewed member displacements can move. Stack slots, other
// classes and arithmetic constants retain their exact per-build values.
output.push('enum class Member { Early, Late, World };',
    'struct Field { unsigned index,offset,base; Member member; bool baseOnly=false; };',
    'inline constexpr Field fields[]={');
for (const [id,early,late] of fields) {
    const s=spec(id), bytes=s.probe.split(' ');
    for(const offset of [...early,...late]) {
        const word=parseInt(bytes[offset+1]+bytes[offset],16);
        let member;
        if(late.includes(offset)) member='Late';
        else if(word>=0x324 && word<=0x570 && bytes[offset+2]==='00' && bytes[offset+3]==='00') member='Early';
        else if([0x140982,0x38fc90,0x38fd12,0x38fe1d,0x38fe70,0x38ff5d,0x38ff64,0x847aa8].includes(id)) member='World';
        else continue;
        const base=member==='World'?parseInt(bytes[offset],16):word;
        const width=member==='World'?1:2;
        if(offset+width>s.bytes.length || !Number.isInteger(base) ||
           (member==='World' && base>0x6c) || (member!=='World' && (base<0x324 || base>0x1400)))
            throw Error('Invalid member in '+hex(id));
        output.push('    {'+s.index+','+offset+',0x'+hex(base)+',Member::'+member+'},');
    }
}
// The original compiler's probes extend beyond the shorter December
// spans. Two operands also appear in the following function's own probe.
for (const [id,at,base,member] of [[0x30a7ac,99,0xdc0,'Late'],[0x30a7ac,112,0xdc4,'Late'],[0x309c48,35,0x324,'Early']]) {
    const s=spec(id), bytes=s.probe.split(' ');
    if(at<s.bytes.length || parseInt(bytes[at+1]+bytes[at],16)!==base)
        throw Error('Unexpected base member in '+hex(id));
    output.push('    {'+s.index+','+at+',0x'+hex(base)+',Member::'+member+',true},');
}
output.push('};','}','');
fs.writeFileSync('src/generated/expanded_bindings.hpp', output.join('\n'));