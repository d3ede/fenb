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
    config = (args.after_ini if path.name == 'after' and args.after_ini else args.ini).read_bytes()
    engine = not (args.baseline_engine_off and path.name == 'before')
    for key, value in {'enabled': effects, 'open_on_start': 0, 'engine_optimizations': engine}.items():
        config, count = re.subn(rb'(?m)^'+key.encode()+rb'=[^\r\n]*',
                                f'{key}={int(value)}'.encode(), config)
        if count != 1:
            raise ValueError(f'Expected one {key} in FENB.ini')
    (path / 'FENB.ini').write_bytes(config)
    env = dict(os.environ, PATH=str(args.ini.resolve().parent)+os.pathsep+os.environ['PATH'])
    for key in ('FENB_REPLAY_SYSTEM_FANS', 'FENB_REPLAY_STATIC_VIEW'):
        env.pop(key, None)
    env.pop('FENB_REPLAY_ON12', None)
    if args.on12_after and path.name == 'after':
        env['FENB_REPLAY_ON12'] = '1'
    env.pop('FENB_REPLAY_RESIDENT', None)
    if args.resident or (args.resident_after and path.name == 'after'):
        env['FENB_REPLAY_RESIDENT'] = '1'
    for key in ('DRIVER', 'NO_RASTER', 'TRAIL_WARMUP', 'ALTERNATE'):
        env.pop('FENB_REPLAY_' + key, None)
    if path.name == 'after':
        if args.driver_after:
            env['FENB_REPLAY_DRIVER'] = '1'
        if args.states_after:
            env['FENB_REPLAY_NO_RASTER'] = '1'
    env.pop('FENB_REPLAY_ONLINE', None)
    if args.online_after and path.name == 'after':
        env['FENB_REPLAY_ONLINE'] = '1'
    env.pop('FENB_REPLAY_COMPACT', None)
    if args.compact_after and path.name == 'after':
        env['FENB_REPLAY_COMPACT'] = '1'
    env.pop('FENB_REPLAY_HALF', None)
    env.pop('FENB_REPLAY_FAN_TEXTURE', None)
    if path.name == 'after':
        if args.half_after:
            env['FENB_REPLAY_HALF'] = '1'
        if args.fan_texture:
            env['FENB_REPLAY_FAN_TEXTURE'] = str(args.fan_texture)
    env.pop('FENB_REPLAY_EXCLUDE', None)
    if args.exclude_after and path.name == 'after' and args.exclude_after != 'poses':
        env['FENB_REPLAY_EXCLUDE'] = args.exclude_after
    env.pop('FENB_REPLAY_NO_POSES', None)
    if args.no_poses or ((args.exclude_after == 'poses' or args.skip_poses_after) and path.name == 'after'):
        env['FENB_REPLAY_NO_POSES'] = '1'
    env.pop('FENB_REPLAY_REPEAT_INPUTS', None)
    if args.repeat_inputs:
        env['FENB_REPLAY_REPEAT_INPUTS'] = '1'
    if args.system_fans:
        env['FENB_REPLAY_SYSTEM_FANS'] = '1'
    if args.static_view is not None:
        env['FENB_REPLAY_STATIC_VIEW'] = str(args.static_view)
    env.pop('FENB_REPLAY_THROUGHPUT', None)
    if args.throughput:
        env['FENB_REPLAY_THROUGHPUT'] = '1'
    env.pop('FENB_REPLAY_CPU', None)
    if args.cpu is not None:
        env['FENB_REPLAY_CPU'] = str(args.cpu)
    result = subprocess.run([args.exe.resolve(), tape, str(args.samples), *turns], cwd=path, env=env,
                            creationflags=subprocess.CREATE_NO_WINDOW, timeout=180, capture_output=True)
    if result.returncode or b'headless=1' not in result.stdout:
        raise RuntimeError(result.stdout[-512:], result.stderr[-512:], result.returncode)
    checks = {k.decode():int(v) for k,v in re.findall(
        rb'(measured_inputs|model_scopes|poses|mismatched|ready|fallback|disabled|excluded|replaced|repeated|resident_versions|resident_bytes)=(\d+)',result.stdout)}
    if 'FENB_REPLAY_RESIDENT' in env and not checks.get('resident_versions'):
        raise RuntimeError('No preloaded snapshots')
    if path.name == 'after':
        if args.on12_after and b'on12=1' not in result.stdout:
            raise RuntimeError('No D3D9On12 backend')
        if args.driver_after and b'driver_only=1' not in result.stdout:
            raise RuntimeError('Replay does not support a driver-only control')
        if args.states_after and b'no_raster=1' not in result.stdout:
            raise RuntimeError('Replay does not support state-only control')
        if args.online_after and b'online=1' not in result.stdout:
            raise RuntimeError('No online input filtering')
        if args.compact_after and 'replaced' not in checks:
            raise RuntimeError('Replay does not support input compaction')
        if args.half_after and b'half_size=1' not in result.stdout:
            raise RuntimeError('Replay does not support half-resolution diagnostics')
        if (args.exclude_after == 'poses' or args.skip_poses_after) and not (checks.get('poses') and checks.get('disabled')):
            raise RuntimeError('Expected recorded pose work to be disabled')
        if args.exclude_after and args.exclude_after != 'poses' and not checks.get('excluded'):
            raise RuntimeError('Expected excluded draws')
        if args.fan_texture and f'fan_texture={args.fan_texture}\n'.encode() not in result.stdout.replace(b'\r', b''):
            raise RuntimeError('Replay does not support filtering a single particle texture')
    if checks.get('mismatched'):
        print(f"Warning: {checks['mismatched']} pose checksum differences in {path.name}")
    with (path / 'frames.csv').open() as f:
        rows = list(csv.DictReader(f))
    if args.throughput:
        if len(rows) != args.samples or any(int(r['views']) != args.views or int(r['iteration']) != i
                                             for i, r in enumerate(rows)):
            raise RuntimeError('Incomplete route')
        times = [float(r['route_ms']) / args.views for r in rows]
        cycles = [int(r['cycles']) / args.views for r in rows] if 'cycles' in rows[0] else None
        return dict(dll=sha(dll), replay=checks, route_cycles=cycles, fps=1000 / statistics.mean(times),
                    median_ms=statistics.median(times), route_mean_ms=times,
                    p95_ms=float(np.percentile(times, 95)))
    times = [float(r['complete_ms']) for r in rows]
    views = sorted({int(r['view']) for r in rows})
    if len(rows) != len(views)*args.samples:
        raise RuntimeError('Incomplete route')
    return dict(dll=sha(dll), replay=checks, median_ms=statistics.median(times),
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
    parser.add_argument('--no-effects', action='store_true', help='measure native rendering without visual effects')
    parser.add_argument('--baseline-engine-off', action='store_true',
                        help='turn off engine optimizations only in the before arm')
    parser.add_argument('--system-fans', action='store_true', help='model system-memory XYZ/UV quads on old tapes only')
    parser.add_argument('--after-ini', type=Path, help='optional second FENB.ini for paired setting comparisons')
    parser.add_argument('--on12-after', action='store_true', help='test D3D9On12 in the second arm')
    parser.add_argument('--resident', action='store_true', help='preload complete per-view texture snapshots')
    parser.add_argument('--resident-after', action='store_true', help='preload snapshots only in the second arm')
    parser.add_argument('--driver-after', action='store_true',
                        help='send the second stream directly to D3D9 without loading FENB')
    parser.add_argument('--states-after', action='store_true',
                        help='measure only state, setup and upload work in the second arm')
    parser.add_argument('--online-after', action='store_true', help='include state filtering in measured replay time')
    parser.add_argument('--compact-after', action='store_true',
                        help='prune redundant state commands offline in the second arm, verify the images')
    parser.add_argument('--half-after', action='store_true', help='halve both output dimensions in the second arm')
    parser.add_argument('--fan-texture', type=int, help='limit --exclude-after fans to a texture ID in this tape')
    parser.add_argument('--exclude-after', choices=['fans','terrain','rigid','shader','mesh','poses','replicas','groups','groupsfx'],
                        help='diagnostic omission in the second arm, only for throughput tests')
    parser.add_argument('--skip-poses-after', action='store_true',
                        help='omit pose work alongside diagnostic group exclusions in the second arm')
    parser.add_argument('--no-poses', action='store_true', help='omit recorded CPU pose work in both runs')
    parser.add_argument('--repeat-inputs', action='store_true', help='synthetic repeated state and binding submissions')
    parser.add_argument('--static-view', type=int, help='repeat one zero-based view, excluding recorded resource uploads')
    parser.add_argument('--paired', action='store_true', help='alternate complete routes on two isolated devices')
    parser.add_argument('--keep-view', type=int, default=-1, help='keep only this pair of BGRX buffers')
    parser.add_argument('--throughput', action='store_true', help='include Present and wait for the GPU once per route, no snapshots')
    parser.add_argument('--reverse', action='store_true', help='start each paired run with the second build')
    parser.add_argument('--cpu', type=int, choices=range(32), metavar='0..31', help='pin only the replay thread to a logical processor')
    args = parser.parse_args()
    if args.on12_after and not args.paired:
        parser.error('backend comparison requires --paired')
    if args.resident_after and (args.resident or not args.paired):
        parser.error('use --resident-after in paired tests without --resident')
    if (args.resident or args.resident_after) and args.static_view is not None:
        parser.error('the static view already preloads its resources')
    if args.driver_after and (not args.paired or not args.no_effects or args.after_ini or args.half_after):
        parser.error('the driver control requires --paired --no-effects with default settings')
    if args.states_after and (not args.paired or not args.throughput or args.exclude_after or args.half_after):
        parser.error('the state control requires paired throughput without exclusions or scaling')
    if args.online_after and (not args.paired or args.compact_after or args.exclude_after or args.repeat_inputs):
        parser.error('online filtering requires paired raw inputs')
    grouped = args.exclude_after in ('groups', 'groupsfx')
    if args.skip_poses_after and not grouped:
        parser.error('--skip-poses-after requires a grouped exclusion')
    if args.compact_after and (not args.paired or args.half_after or (args.exclude_after and not grouped)
                               or args.after_ini or args.repeat_inputs):
        parser.error('compaction requires paired raw inputs or a grouped diagnostic exclusion')
    if args.fan_texture is not None and (args.exclude_after != 'fans' or not 1 <= args.fan_texture <= 100000):
        parser.error('--fan-texture requires --exclude-after fans and a positive tape texture ID')
    if args.half_after and (not args.paired or not args.throughput or args.exclude_after or args.after_ini):
        parser.error('--half-after requires a paired throughput test with all draws and identical settings')
    if args.after_ini and (not args.paired or args.exclude_after):
        parser.error('comparing settings requires --paired without diagnostic omissions')
    if args.exclude_after and (not args.throughput or not args.paired or args.no_poses):
        parser.error('diagnostic omissions require paired throughput with the default pose settings')
    if args.throughput and args.keep_view >= 0:
        parser.error('--throughput does not capture images')
    if args.reverse and not args.paired:
        parser.error('--reverse requires --paired')
    tape = args.tape.resolve()
    with tape.open('rb') as f:
        magic, version, w, h, views, draws, objects, missing, skipped, bounded, size = struct.unpack('<11I', f.read(44))
    if version not in (1, 2) or (magic, size) != (0x31504646, tape.stat().st_size) or not 1 <= views <= 10:
        raise RuntimeError('Incomplete or incompatible scene')
    if args.repeat_inputs and version==2:
        parser.error('Version 2 already contains measured setter submissions')
    if args.static_view is not None and not 0 <= args.static_view < views:
        parser.error('--static-view is out of range')
    args.views = views
    report = dict(exclude_after=args.exclude_after, version=version, tape=sha(tape), ini=sha(args.ini), width=w, height=h, views=views, draws=draws,
                  assets=objects, missing=missing, skipped=skipped, bounded=bounded,
                  effects=not args.no_effects, baseline_engine=not args.baseline_engine_off,
                  legacy_system_fans=args.system_fans, static_view=args.static_view,
                  samples_per_view=args.samples, paired=args.paired, reverse=args.reverse,
                  no_poses=args.no_poses, repeat_inputs=args.repeat_inputs, throughput=args.throughput, cpu=args.cpu, delta=[])
    if args.resident or args.resident_after:
        report['resident'] = 'both' if args.resident else 'after'
    if args.driver_after:
        report['driver_after'] = True
    if args.states_after:
        report['states_after'] = True
    if args.skip_poses_after:
        report['skip_poses_after'] = True
    if args.online_after:
        report['online_after'] = True
    if args.compact_after:
        report['compact_after'] = True
    if args.half_after:
        report['after_size'] = [(w+1)//2, (h+1)//2]
    if args.fan_texture:
        report['fan_texture'] = args.fan_texture
    if args.after_ini:
        report['after_ini'] = sha(args.after_ini)
    if missing or skipped:
        print('Partial capture. Inspect the views before interpreting the timings.')
    args.out.mkdir(parents=True, exist_ok=True)
    if shutil.disk_usage(args.out).free < (512 << 20) + (0 if args.throughput else w*h*views*8):
        raise RuntimeError('Insufficient temporary disk space')
    with tempfile.TemporaryDirectory(dir=args.out) as folder:
        root = Path(folder)
        if args.paired:
            pair = 'Local\\FENBRoute-' + uuid.uuid4().hex
            with ThreadPoolExecutor(max_workers=2) as pool:
                tasks = {key: pool.submit(measure, args, tape, getattr(args, key).resolve(),
                                          root/key, not args.no_effects, (pair, str(i ^ int(args.reverse))))
                         for i, key in enumerate(('before', 'after'))}
                for key, task in tasks.items():
                    report[key] = task.result()
        else:
            for key in ('before', 'after'):
                report[key] = measure(args, tape, getattr(args, key).resolve(), root/key, not args.no_effects)
        for key in ('before', 'after'):
            if args.throughput:
                print(key, report[key]['fps'], 'replay frames/s', flush=True)
            else:
                print(key, report[key]['median_ms'], 'ms', flush=True)
        for i in range(0 if args.throughput else views):
            paths = [root/name/f'view-{i}.raw' for name in ('before', 'after')]
            a, b = [np.fromfile(p, np.uint8).reshape((w*h, 4))[:, :3] for p in paths]
            diff = np.abs(a.astype(np.int16)-b)
            report['delta'].append(dict(mae=float(diff.mean()),
                                        fraction_over_8=float((diff.max(axis=1)>8).mean()),
                                        p99=float(np.percentile(diff, 99))))
            if i == args.keep_view:
                for name, p in zip(('before', 'after'), paths):
                    shutil.copyfile(p, args.out/f'{name}-{i}.raw')
    if args.on12_after:
        report['on12_after'] = True
    if args.driver_after:
        report['after']['dll'] = None
    (args.out/'report.json').write_text(json.dumps(report, indent=2)+'\n', encoding='utf8')
    ratio = (report['after']['fps'] / report['before']['fps'] if args.throughput else
             report['before']['median_ms'] / report['after']['median_ms'])
    print(f"{ratio:.2f}x on replay only")


if __name__ == '__main__':
    main()
