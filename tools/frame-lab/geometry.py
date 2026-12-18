"""Estimate indexed geometry reuse from a complete, trusted frame-lab v2 tape.

Counts candidate repeats, never drops draws. Relaxed keys deliberately ignore
state. None of the counts establishes correctness or performance of a merge.
"""
import argparse
from collections import Counter
import json
import mmap
from pathlib import Path
import struct

from fan_materials import HEADER, PACKET, WORD

FRAME, END, CLEAR, MESH, PATCH, TEXTURE, LEVEL = range(1, 8)
VS, PS, FVF, DECL, STREAM, INDEX, BIND = 21, 22, 29, 30, 31, 32, 33
DRAW, INDEXED, UP, UP_INDEXED = range(34, 38)
STREAM_INFO = struct.Struct('<3I')


def analyze(tape):
    if not HEADER.size <= len(tape) <= 320 << 20:
        raise ValueError('Bad capture length')
    magic, version, _, _, views, draws, _, missing, skipped, limited, size = HEADER.unpack_from(tape)
    if (magic != 0x31504646 or version != 2 or not 1 <= views <= 10 or
            missing or skipped or limited or size != len(tape)):
        raise ValueError('Incomplete or incompatible scene')
    pos = HEADER.size
    rows = []
    differences = {'instance': Counter(), 'batch': Counter()}
    revisions = Counter()
    active = False
    while pos < size:
        if pos + PACKET.size > size:
            raise ValueError('Truncated packet')
        op, length, a, b, c, d, e, f = PACKET.unpack_from(tape, pos)
        data = pos + PACKET.size
        pos = data + ((length + 3) & ~3)
        if pos > size:
            raise ValueError('Truncated payload')
        if op == FRAME and not active:
            active = True
            stats = Counter()
            sets = {}
            previous = {}
            state = {}
            bound = {}
            last_state = {}
            last_world = world = None
            last_end = None
            layout = stream = None
            index = vs = ps = texture = 0
            continue
        if not active or op == FRAME:
            raise ValueError('Bad frame boundary')
        if op == END:
            rows.append(dict(stats))
            active = False
        elif op in (MESH, PATCH, TEXTURE, LEVEL):
            revisions[a] += 1
            if op == LEVEL:
                for slot, resource in bound.items():
                    if resource == a:
                        state[BIND,slot,0] = (a,revisions[a])
        elif 11 <= op <= 20 or 26 <= op <= 28:
            # Exclude world transforms and vertex shader constants only.
            if op == 14 and a == 256:
                world = tape[data:data+length]
                continue
            if op >= 26:
                width = 4 if op == 28 else 16
                if length != b*width:
                    raise ValueError('Bad pixel constant size')
                for i in range(b):
                    state[op,a+i,0] = tape[data+i*width:data+(i+1)*width]
            else:
                state[op,a,b] = tape[data:data+length]
        elif op == CLEAR:
            previous.clear()
        elif op in (VS, PS, FVF, DECL, STREAM, INDEX, BIND):
            if length != (12 if op == STREAM else 4):
                raise ValueError('Bad state size')
            x = WORD.unpack_from(tape, data)[0]
            if op == VS:
                vs = x
            elif op == PS:
                ps = x
            elif op in (FVF, DECL):
                layout = (op, x)
            elif op == STREAM:
                stream = STREAM_INFO.unpack_from(tape, data)
            elif op == INDEX:
                index = x
            else:
                bound[a] = x
                state[op,a,0] = (x,revisions[x])
                if a == 0:
                    texture = x
        elif op in (DRAW, UP, UP_INDEXED, INDEXED):
            stats['draws'] += 1
            if op != INDEXED:
                previous.clear()
                if op in (UP, UP_INDEXED):
                    stream = None
                if op == UP_INDEXED:
                    index = 0
                continue
            if not (stream and stream[0] and index and layout):
                raise ValueError('Missing indexed inputs')
            stats['indexed'] += 1
            stats['indexed_shader' if vs else 'indexed_fixed'] += 1
            stats['primitives'] += f
            # Reuse of the exact bound buffers, ranges and layout. Treat
            # even a partial write as a new version of the whole buffer.
            mesh = (layout, stream, revisions[stream[0]], index, revisions[index], a, b, c, d, e, f)
            material = (layout, vs, ps, texture, revisions[texture], a)
            for tag, key in (('mesh',mesh), ('instance',(mesh,material)), ('batch',material)):
                seen = sets.setdefault(tag,set())
                stats[tag+'_unordered'] += int(key in seen)
                adjacent = previous.get(tag) == key
                stats[tag+'_adjacent'] += int(adjacent)
                if adjacent and tag in differences:
                    stats[tag+('_shader' if vs else '_fixed')] += 1
                    if state == last_state:
                        stats[tag+'_state'] += 1
                        if not vs:
                            form = 'world' if world != last_world else 'same_world'
                            stats[tag+'_'+form] += 1
                            if tag == 'batch':
                                stats['batch_layout_'+str(layout[1])+'_'+form] += 1
                                if last_end == (stream,revisions[stream[0]],index,revisions[index],b,e) and a == 4:
                                    stats['contiguous_'+form] += 1
                        stats[tag+('_shader_state' if vs else '_fixed_state')] += 1
                    else:
                        changed = [k for k in state if state[k] != last_state.get(k)]
                        for k in changed:
                            differences[tag]['/'.join(map(str,k))] += 1
                        if changed == [(11,60,0)]:
                            stats[tag+'_only_tint'] += 1
                seen.add(key)
                previous[tag] = key
            last_state = state.copy()
            last_world = world
            last_end = (stream,revisions[stream[0]],index,revisions[index],b,e+3*f)
    if active or len(rows) != views or sum(row.get('draws',0) for row in rows) != draws:
        raise ValueError('Unexpected frame or draw count')
    total = sum((Counter(row) for row in rows), Counter())
    return dict(views=views, per_view=rows, differences=differences, mean={k:round(v/views,2) for k,v in total.items()})


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('tape', type=Path)
    args = parser.parse_args()
    with args.tape.open('rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as tape:
        print(json.dumps(analyze(tape), indent=2))
