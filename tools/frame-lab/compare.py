"""Replay a trusted, locally captured scene with two local x86 FENB builds."""
import argparse
import csv
from concurrent.futures import ThreadPoolExecutor
import uuid
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import statistics
import struct
import subprocess
import tempfile

import numpy as np


def sha(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def measure(args, tape, dll, path, effects, turns=()):
    (path / 'mods').mkdir(parents=True)
    shutil.copyfile(dll, path / 'mods/FENB.dll')
    config = args.ini.read_bytes()
    for key, value in {'enabled': effects, 'open_on_start': 0, 'engine_optimizations': 1}.items():
        config, count = re.subn(rb'(?m)^'+key.encode()+rb'=[^\r\n]*',
                                f'{key}={int(value)}'.encode(), config)
        if count != 1:
            raise ValueError(f'Expected one {key} in FENB.ini')
    (path / 'FENB.ini').write_bytes(config)
    env = dict(os.environ, PATH=str(args.ini.resolve().parent)+os.pathsep+os.environ['PATH'])
    result = subprocess.run([args.exe.resolve(), tape, str(args.samples), *turns], cwd=path, env=env,
                            creationflags=subprocess.CREATE_NO_WINDOW, timeout=180, capture_output=True)
    if result.returncode or b'headless=1' not in result.stdout:
        raise RuntimeError(result.stdout[-512:], result.stderr[-512:], result.returncode)
    with (path / 'frames.csv').open() as f:
        rows = list(csv.DictReader(f))
    times = [float(r['complete_ms']) for r in rows]
    views = sorted({int(r['view']) for r in rows})
    if len(rows) != len(views)*args.samples:
        raise RuntimeError('Incomplete route')
    return dict(dll=sha(dll), median_ms=statistics.median(times),
                submit_ms=statistics.median(float(r['submit_ms']) for r in rows),
                p95_ms=float(np.percentile(times, 95)),
                views_ms=[statistics.median(float(r['complete_ms']) for r in rows
                                           if int(r['view']) == i) for i in views],
                images=[sha(path / f'view-{i}.raw') for i in views])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('tape', 'ini', 'exe', 'before', 'after', 'out'):
        parser.add_argument(key, type=Path)
    parser.add_argument('--samples', type=int, default=20, choices=range(1, 401), metavar='1..400')
    parser.add_argument('--paired', action='store_true', help='alternate complete routes on two isolated devices')
    parser.add_argument('--keep-view', type=int, default=-1, help='keep only this pair of BGRX buffers')
    args = parser.parse_args()
    tape = args.tape.resolve()
    with tape.open('rb') as f:
        magic, version, w, h, views, draws, objects, missing, skipped, bounded, size = struct.unpack('<11I', f.read(44))
    if (magic, version, size) != (0x31504646, 1, tape.stat().st_size) or not 1 <= views <= 10:
        raise RuntimeError('Incomplete or incompatible scene')
    report = dict(tape=sha(tape), ini=sha(args.ini), width=w, height=h, views=views, draws=draws,
                  assets=objects, missing=missing, skipped=skipped, bounded=bounded,
                  samples_per_view=args.samples, paired=args.paired, delta=[])
    if missing or skipped:
        print('Partial capture. Inspect the views before interpreting the timings.')
    args.out.mkdir(parents=True, exist_ok=True)
    if shutil.disk_usage(args.out).free < (512 << 20) + w*h*views*8:
        raise RuntimeError('Insufficient temporary disk space')
    with tempfile.TemporaryDirectory(dir=args.out) as folder:
        root = Path(folder)
        if args.paired:
            pair = 'Local\\FENBRoute-' + uuid.uuid4().hex
            with ThreadPoolExecutor(max_workers=2) as pool:
                tasks = {key: pool.submit(measure, args, tape, getattr(args, key).resolve(),
                                          root/key, True, (pair, str(i)))
                         for i, key in enumerate(('before', 'after'))}
                for key, task in tasks.items():
                    report[key] = task.result()
        else:
            for key in ('before', 'after'):
                report[key] = measure(args, tape, getattr(args, key).resolve(), root/key, True)
        for key in ('before', 'after'):
            print(key, report[key]['median_ms'], 'ms', flush=True)
        for i in range(views):
            paths = [root/name/f'view-{i}.raw' for name in ('before', 'after')]
            a, b = [np.fromfile(p, np.uint8).reshape((w*h, 4))[:, :3] for p in paths]
            diff = np.abs(a.astype(np.int16)-b)
            report['delta'].append(dict(mae=float(diff.mean()),
                                        fraction_over_8=float((diff.max(axis=1)>8).mean()),
                                        p99=float(np.percentile(diff, 99))))
            if i == args.keep_view:
                for name, p in zip(('before', 'after'), paths):
                    shutil.copyfile(p, args.out/f'{name}-{i}.raw')
    (args.out/'report.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf8')
    print(f"{report['before']['median_ms']/report['after']['median_ms']:.2f}x on replay only")


if __name__ == '__main__':
    main()
