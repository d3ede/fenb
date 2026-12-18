"""Count particle draws by local texture ID in a trusted frame-lab capture."""
import argparse
from collections import Counter
import hashlib
import json
import mmap
from pathlib import Path
import struct

HEADER = struct.Struct('<11I')
PACKET = struct.Struct('<8I')
WORD = struct.Struct('<I')
# Op values from format.hpp
FRAME, TEXTURE, LEVEL, VS, FVF, DECL, BIND, DRAW, MODEL = 1, 6, 7, 21, 29, 30, 33, 34, 38


def analyze(tape, catalog):
    if not HEADER.size <= len(tape) <= 320 << 20:
        raise ValueError('Bad capture length')
    magic, version, _, _, views, _, _, _, _, _, size = HEADER.unpack_from(tape)
    if magic != 0x31504646 or version not in (1, 2) or not 1 <= views <= 10 or size != len(tape):
        raise ValueError('Incomplete or incompatible scene')
    dimensions, hashes, counts, scoped = {}, {}, Counter(), Counter()
    pos = HEADER.size
    frame = fvf = shader = texture = model = 0
    while pos < size:
        if pos + PACKET.size > size:
            raise ValueError('Truncated packet')
        op, length, a, b, c, _, _, _ = PACKET.unpack_from(tape, pos)
        data = pos + PACKET.size
        pos = data + ((length + 3) & ~3)
        if pos > size:
            raise ValueError('Truncated payload')
        if op == FRAME:
            frame += 1
            fvf = shader = texture = model = 0
        elif op == TEXTURE:
            dimensions[a] = [b, c]
        elif op == LEVEL and b == 0:
            digest = hashlib.sha256(memoryview(tape)[data:data + length]).hexdigest()
            if hashes.setdefault(a, digest) != digest:
                hashes[a] = None  # The texture changes during the route.
        elif op == MODEL:
            model = a
        elif op == DECL:
            fvf = 0
        elif op in (VS, FVF) or (op == BIND and a == 0):
            if length != 4:
                raise ValueError('Bad state size')
            value = WORD.unpack_from(tape, data)[0]
            if op == VS:
                shader = value
            elif op == FVF:
                fvf = value
            else:
                texture = value
        elif op == DRAW and a == 6 and c == 2 and fvf == 0x102 and not shader:
            counts[texture, frame] += 1
            if model:
                scoped[texture] += 1
    if frame != views:
        raise ValueError('Unexpected number of views')
    materials = []
    for texture in sorted({key[0] for key in counts}):
        per_view = [counts[texture, i] for i in range(1, views + 1)]
        digest = hashes.get(texture)
        materials.append(dict(texture=texture, dimensions=dimensions.get(texture), draws=sum(per_view),
                              per_view=per_view, in_model=scoped[texture], sha256=digest,
                              names=catalog.get(digest, [])))
    return dict(views=views, draws=sum(counts.values()),
                materials=sorted(materials, key=lambda x: -x['draws']))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('tape', type=Path)
    args = parser.parse_args()
    catalog = {}
    for entry in json.loads(Path(__file__).resolve().parents[1].joinpath('sfx-materials.json').read_bytes()):
        catalog.setdefault(entry['sha256'], []).append(entry['file'])
    with args.tape.open('rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as tape:
        print(json.dumps(analyze(tape, catalog), indent=2))
