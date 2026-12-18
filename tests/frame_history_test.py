"""Offline contract of published 60- and 108-word frame histories."""

import struct
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from frame_history import BASE, FIELDS, Snapshot, accumulate, rendering


def build(words, frame=10, slow_id=10, slot=1):
    page = bytearray(4 * (BASE + 2 + 257 * words))
    struct.pack_into("<II", page, 79 * 4, 1, slot + 1)
    struct.pack_into("<I", page, (81 + 10 * (slot % 256)) * 4, frame)
    struct.pack_into("<II", page, BASE * 4, 0x31485046, words)
    row = [0] * words
    row[0], row[1], row[2], row[7] = frame, frame * 100, frame * 500, 7
    if words == 108:
        row[60] = frame * 50  # hitTestMsgUs
        row[79] = frame * 2  # hitTestMsgCalls
        row[98] = frame * 3  # positionHits
        row[103] = frame * 25  # ioRenderUs
        row[107] = frame * 9  # waitActorsUs
    struct.pack_into(f"<{words}I", page, (BASE + 2) * 4, *row)
    row[0] = slow_id
    struct.pack_into(f"<{words}I", page, (BASE + 2 + (1 + slot % 256) * words) * 4, *row)
    return page


assert len(FIELDS) == 107 and len(set(FIELDS)) == 107
for width in (60, 108):
    old = Snapshot(build(width, 5, 5))
    latest = Snapshot(build(width, slot=257))
    assert old.extended and latest.extended
    row = dict(zip(FIELDS, latest.phases(257), strict=True))
    assert row["cpuUs"] == 1000
    totals = Counter()
    accumulate(totals, old, latest)
    assert totals["frames"] == 5 and totals["offEstimateUs"] == 2000
    if width == 60:
        assert row["hitTestMsgUs"] is None and row["waitActorsUs"] is None
    else:
        assert row["hitTestMsgUs"] == 500 and totals["hitTestMsgCalls"] == 10
        assert totals["positionHits"] == 15 and totals["ioRenderUs"] == 125
        assert totals["waitActorsUs"] == 45
    assert all(v is None for v in Snapshot(build(width, 10, 9)).phases(1))
assert not Snapshot(build(108)[: BASE * 4]).extended
assert not Snapshot(build(107)).extended
def extended(n, tag=0x314A424F):
    page = build(108)
    struct.pack_into("<I", page, 12, 31 * n)
    page += bytes(48)
    page += struct.pack("<14I", 0x31535046, n, *([2 * n] * 6), *([40 * n] * 6))
    page += struct.pack("<7I", 0x314E4146, *([62 * n] * 6))
    page += struct.pack("<3I", 0x314C5254, 93*n, 31*n)
    page += struct.pack("<5I", 0x31534956, 124*n, 93*n, 31*n, 62*n)
    page += struct.pack("<31I", tag, n, 260*n, n, 10*n, *([3*n]*13), *([20*n]*13))
    return Snapshot(page)


assert not rendering(Snapshot(build(108)), extended(3))
detail = rendering(extended(2), extended(5))
assert detail["samples"] == 3 and detail["screen"] == {"calls": 2, "drawUs": 40}
assert detail["perFrame"]["mirrored"] == 2
assert detail["trailPerFrame"] == {"captured": 3, "reused": 1}
assert detail["visibilityPerFrame"]["rigidRejected"] == 1
assert detail["visibilityPerFrame"]["spriteDrawsSaved"] == 2
obj = detail["renderObject"]
assert obj["setterTimingStride"] == 1
sparse = rendering(extended(2, 0x324A424F), extended(5, 0x324A424F))["renderObject"]
assert sparse["setterTimingStride"] == 32 and sparse["exclusive"] == obj["exclusive"]
assert obj["samples"] == obj["framesWithSort"] == 3 and obj["beforeFirstSortUs"] == 10
assert obj["exclusive"]["state"] == {"calls": 3, "us": 20}
assert obj["exclusive"]["remaining"] == {"us": 20}
assert sum(g["us"] for g in obj["exclusive"].values()) == obj["totalUs"]
assert not rendering(extended(3), extended(3))
print("PASS historical and current fields, mismatched frames, short mappings, wrap and sums")
