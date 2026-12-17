"""Read a pair of existing per-process EFX1 snapshots. No injection or log."""

import ctypes as c
import json
import struct
import sys
import time
from collections import Counter

from frame_history import ROW, SIZE, accumulate, snapshot

LAYOUT = struct.Struct("<12I")
FIELDS = [
    "resourceFlushes",
    "deferredWrites",
    "rigidPasses",
    "rigidReuses",
    "partialPasses",
    "untrackedPasses",
    "rigidDraws",
    "animatedDraws",
    "grassCommands",
    "mirrorCommands",
    "surfaceCommands",
]


def read(address):
    frame = snapshot(address, SIZE + LAYOUT.size)
    tag, *values = LAYOUT.unpack_from(frame.raw, SIZE)
    if tag != 0x31584645 or frame.layout is not ROW:
        raise ValueError("This FENB build has no EFX1 counters.")
    return frame, values


def measure(pid, seconds):
    kernel = c.WinDLL("kernel32", use_last_error=True)
    kernel.OpenFileMappingW.restype = kernel.MapViewOfFile.restype = c.c_void_p
    handle = kernel.OpenFileMappingW(4, False, "Local\\FENBPerformance1_" + str(pid))
    if not handle:
        raise ValueError("No FENB snapshot for this process.")
    page = kernel.MapViewOfFile(c.c_void_p(handle), 4, 0, 0, SIZE + LAYOUT.size)
    try:
        if not page:
            raise ValueError("The snapshot does not contain effect counters.")
        a, start = read(page)
        begin = time.perf_counter()
        time.sleep(seconds)
        b, end = read(page)
        elapsed = time.perf_counter() - begin
        n = (b[3] - a[3]) & 0xFFFFFFFF
        if not n:
            raise ValueError("No frames in the measurement interval.")
        result = {"frames": n, "fps": round(n / elapsed, 2), "engine": bool(b[2])}
        delta = lambda x, y: round(((y - x) & 0xFFFFFFFF) / n, 3)
        result["perFrame"] = {name: delta(x, y) for name, x, y in zip(FIELDS, start, end)}
        for j, key in [(44, "fxDraws"), (57, "blockAppliesSaved"), (59, "bufferedDrawsSaved")]:
            result["perFrame"][key] = delta(a[j], b[j])
        phases = Counter()
        accumulate(phases, a, b)
        if phases["frames"]:
            result["ms"] = {
                key: round(phases[key + "Us"] / (1000 * phases["frames"]), 3)
                for key in ("gather", "scene", "present", "cpu", "wall")
            }
        return result
    finally:
        if page:
            kernel.UnmapViewOfFile(c.c_void_p(page))
        kernel.CloseHandle(c.c_void_p(handle))


if __name__ == "__main__":
    try:
        if len(sys.argv) not in (2, 3):
            raise ValueError("Usage: effect_history.py PID [seconds]")
        print(
            json.dumps(measure(int(sys.argv[1]), float(sys.argv[2]) if len(sys.argv) == 3 else 5), indent=2)
        )
    except (ValueError, RuntimeError) as error:
        sys.exit(str(error))
