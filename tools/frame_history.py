"""Read the FENB performance snapshot. No process access or file output."""

import ctypes as c
import struct
import sys
import time

BASE = 2641
PHASES = [
    "outside",
    "frameMove",
    "receive",
    "legacy",
    "input",
    "world",
    "mover",
    "animation",
    "followers",
    "camera",
    "message",
    "mouseMove",
    "wait",
    "resource",
    "geometry",
    "scene",
    "gather",
    "sort",
    "signs",
    "effects",
    "poseJoin",
    "present",
    "fenb",
]
FIELDS = (
    ["cpuUs", "offEstimateUs", "kcycles", "frameReadOps", "frameReadBytes", "frameWriteBytes", "validMask"]
    + [name + "Us" for name in PHASES]
    + [
        "legacySteps",
        "worldSteps",
        "movers",
        "animations",
        "messages",
        "mouseMoves",
        "textures",
        "buffersCreated",
        "sortItems",
        "colorOpReject",
        "specularReject",
        "activeStageReject",
        "otherMaterialReject",
        "packedJobs",
        "packedUploaded",
        "packedMiss",
        "broadPackets",
        "queuedTotal",
        "warmedTotal",
        "bytesKiBTotal",
        "hitsTotal",
        "evictedTotal",
        "failedTotal",
        "residentKiB",
        "worlds",
        "samplesTotal",
        "landsTotal",
        "uploadHitsTotal",
        "uploadMissesTotal",
    ]
)
OLD_ROW = struct.Struct(f"<{1 + len(FIELDS)}I")
OLD_SIZE = (BASE + 2) * 4 + 257 * OLD_ROW.size
DETAIL = [
    "hitTestMsg",
    "setCursorMsg",
    "rawMsg",
    "captureMsg",
    "timerMsg",
    "nonClientMoveMsg",
    "otherMsg",
    "cursorRead",
    "clientPoint",
    "cursorMove",
    "capture",
    "cursorShape",
    "openFile",
    "readFile",
    "blockingWait",
    "fileTexture",
    "memoryTexture",
    "lockEnter",
    "eventWait",
]
FIELDS.extend(
    [name + "Us" for name in DETAIL]
    + [name + "Calls" for name in DETAIL]
    + [
        "positionHits",
        "conversionHits",
        "captureHits",
        "syncReadBytes",
        "ioReceiveUs",
        "ioRenderUs",
        "ioActorsUs",
        "waitReceiveUs",
        "waitRenderUs",
        "waitActorsUs",
    ]
)
ROW = struct.Struct(f"<{1 + len(FIELDS)}I")
SIZE = (BASE + 2) * 4 + 257 * ROW.size
PASS_NAMES = ("unknown", "offscreen", "screen", "fans", "indexed", "other")
FAN_NAMES = ("sfxChecks", "system", "managed", "uploads", "mirrored", "nativeSaved")
PASS_OFFSET = SIZE + 12 * 4  # EFX1
EXTRA_SIZE = PASS_OFFSET + (14 + 7) * 4
TRAIL_SIZE = EXTRA_SIZE + 12
OBJECT_OFFSET = TRAIL_SIZE + 5 * 4
OBJECT_SIZE = OBJECT_OFFSET + 31 * 4
OBJECT_GROUPS = ("offscreen", "fans", "fvf112", "fvf212", "declarationOrUnknown", "otherDraw",
                 "transform", "texture", "streamOrIndex", "state", "shaderOrLayout", "constants", "remaining")


def rendering(a, b):
    """Native Draw* wall time per sampled frame and fan counters per presented frame."""
    def delta(offset, magic, count):
        rows = []
        for snap in (a, b):
            if snap.layout != ROW or len(snap.raw) < offset + (1 + count) * 4:
                return ()
            tag, *values = struct.unpack_from(f"<{1+count}I", snap.raw, offset)
            if tag != magic:
                return ()
            rows.append(values)
        return tuple((y - x) & 0xFFFFFFFF for x, y in zip(*rows))

    result = {}
    passes = delta(PASS_OFFSET, 0x31535046, 13)
    if passes and passes[0]:
        result["samples"] = passes[0]
        for i, key in enumerate(PASS_NAMES):
            result[key] = dict(calls=round(passes[i+1] / passes[0], 2),
                               drawUs=round(passes[i+7] / passes[0], 2))
    fans = delta(PASS_OFFSET + 14 * 4, 0x314E4146, 6)
    frames = (b[3] - a[3]) & 0xFFFFFFFF
    trails = delta(EXTRA_SIZE, 0x314C5254, 2)
    if trails and frames:
        result["trailPerFrame"] = dict(captured=round(trails[0]/frames, 2), reused=round(trails[1]/frames, 2))
    visibility = delta(TRAIL_SIZE, 0x31534956, 4)
    if visibility and frames:
        keys = ("rigidTested", "rigidBounded", "rigidRejected", "spriteDrawsSaved")
        result["visibilityPerFrame"] = {k: round(n / frames, 2) for k, n in zip(keys, visibility)}
    obj = delta(OBJECT_OFFSET, 0x324A424F, 30)
    stride = 32 if obj else 1
    if not obj:
        obj = delta(OBJECT_OFFSET, 0x314A424F, 30)
    if obj and obj[0]:
        n, total, sorts, before = obj[:4]
        groups = {key: dict(calls=round(obj[4+i]/n, 2), us=round(obj[17+i]/n, 2))
                  for i, key in enumerate(OBJECT_GROUPS)}
        groups["remaining"].pop("calls")
        result["renderObject"] = dict(samples=n, setterTimingStride=stride, totalUs=round(total/n, 2), framesWithSort=sorts,
                                      beforeFirstSortUs=round(before/sorts, 2) if sorts else None,
                                      exclusive=groups)
    if fans and frames:
        result["perFrame"] = {k: round(n / frames, 2) for k, n in zip(FAN_NAMES, fans)}
    return result


class Snapshot:
    def __init__(self, data):
        self.base = struct.unpack_from("<2641I", data)
        if self.base[79] != 1:
            raise ValueError("Unknown frame history format")
        self.raw = data
        self.layout = None
        for layout, size in ((ROW, SIZE), (OLD_ROW, OLD_SIZE)):
            if len(data) >= size and struct.unpack_from("<II", data, 4 * BASE) == (
                0x31485046,
                layout.size // 4,
            ):
                self.layout = layout
                break
        self.extended = self.layout is not None

    def __getitem__(self, key):
        return self.base[key]

    def row(self, j=-1):
        return self.layout.unpack_from(
            self.raw, (BASE + 2) * 4 + self.layout.size * (0 if j < 0 else 1 + j % 256)
        )

    def phases(self, j):
        if self.extended:
            row = self.row(j)
            if row[0] == self[81 + 10 * (j % 256)]:
                return row[1:] + (None,) * (len(FIELDS) + 1 - len(row))
        return (None,) * len(FIELDS)


def map_history(kernel, h):
    for size in (OBJECT_SIZE, TRAIL_SIZE, EXTRA_SIZE, SIZE, OLD_SIZE, BASE * 4):
        page = kernel.MapViewOfFile(c.c_void_p(h), 4, 0, 0, size)
        if page:
            return page, size
    return None, 0


def snapshot(page, size):
    for _ in range(100):
        seq = c.c_uint.from_address(page).value
        if not seq & 1:
            data = c.string_at(page, size)
            if seq == c.c_uint.from_address(page).value:
                return Snapshot(data)
        time.sleep(0.001)
    raise RuntimeError("Snapshot busy")


def accumulate(totals, a, b):
    if not (a.extended and b.extended):
        return
    first, last = a.row(), b.row()
    if first[0] == last[0]:
        return
    totals["frames"] += (last[0] - first[0]) & 0xFFFFFFFF
    for i, name in enumerate(FIELDS[: min(len(first), len(last)) - 1], 1):
        if name == "validMask":
            totals[name] = totals.get(name, 7) & last[i]
        elif name in ("residentKiB", "worlds"):
            totals[name] = last[i]
        else:
            if name == "offEstimateUs":
                name = "wallUs"
            name = name.removesuffix("Total")
            totals[name] += (last[i] - first[i]) & 0xFFFFFFFF
    if totals["validMask"] & 1:
        totals["offEstimateUs"] = max(0, totals["wallUs"] - totals["cpuUs"])


def main(pid, seconds):
    kernel = c.WinDLL("kernel32", use_last_error=True)
    kernel.OpenFileMappingW.restype = kernel.MapViewOfFile.restype = c.c_void_p
    h = kernel.OpenFileMappingW(4, False, "Local\\FENBPerformance1_" + str(pid))
    if not h:
        sys.exit("No FENB snapshot for this PID. Check engine_optimizations and device support.")
    page, size = map_history(kernel, h)
    if not page:
        kernel.CloseHandle(c.c_void_p(h))
        sys.exit("Snapshot predates frame history or is unavailable.")

    def read():
        return snapshot(page, size)

    try:
        a = read()
        if seconds:
            time.sleep(seconds)
        b = read()
        df = (b[3] - a[3]) & 0xFFFFFFFF
        if df:
            print("frames", df)
            names = {
                4: "streams",
                31: "indexed",
                34: "index_savings",
                63: "parts",
                66: "gear_savings",
                67: "replay",
                70: "shader",
                71: "state",
                73: "material",
                74: "alpha",
                75: "fog",
                76: "samplers",
                77: "single",
                78: "material_repeats",
            }
            for i, name in names.items():
                print(name, round(((b[i] - a[i]) & 0xFFFFFFFF) / df, 2))
        if passes := rendering(a, b):
            print("native Draw calls, inclusive wall time (us)", passes)
        if b.extended:
            from collections import Counter

            totals = Counter()
            accumulate(totals, a, b)
            if totals["frames"]:
                print(
                    "per frame",
                    {
                        key: round(value / totals["frames"], 2)
                        for key, value in totals.items()
                        if key not in ("frames", "validMask", "residentKiB", "worlds")
                    },
                )
                print(
                    "validMask",
                    totals["validMask"],
                    "residentKiB",
                    totals["residentKiB"],
                    "worlds",
                    totals["worlds"],
                )
        print(
            "frame ms scene_ms present_ms other_ms focus buffers poses indexed builds texture_requests",
            *(FIELDS if b.extended else ()),
        )
        for j in range(max(0, b[80] - 256), b[80]):
            off = 81 + (j % 256) * 10
            frame, total, scene, present, *other = b[off : off + 10]
            print(
                frame,
                total / 1000,
                scene / 1000,
                present / 1000,
                max(0, total - scene - present) / 1000,
                *other,
                *(b.phases(j) if b.extended else ()),
            )
    finally:
        kernel.UnmapViewOfFile(c.c_void_p(page))
        kernel.CloseHandle(c.c_void_p(h))


if __name__ == "__main__":
    main(int(sys.argv[1]), float(sys.argv[2]) if len(sys.argv) > 2 else 0)
