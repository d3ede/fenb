"""Headless single-device ABBA comparison for adjacent refinement trails."""
import argparse
import csv
import json
import os
from pathlib import Path
import re
import shutil
import statistics
import struct
import subprocess
import tempfile

from compare import sha


def run(args):
    with args.tape.open('rb') as f:
        signature, version, w, h, views, _, _, missing, skipped, limited, size = struct.unpack('<11I', f.read(44))
    if (signature != 0x31504646 or version != 2 or not 1 <= views <= 9 or missing or skipped or
            limited or args.tape.stat().st_size != size):
        raise ValueError('Expected a complete v2 scene with 1..9 views')
    ini = args.ini.read_bytes()
    for key, value in dict(enabled=int(not args.no_effects), engine_optimizations=1, open_on_start=0).items():
        ini, n = re.subn(rb'(?m)^'+key.encode()+rb'=[^\r\n]*', f'{key}={value}'.encode(), ini)
        if n != 1:
            raise ValueError('Invalid settings')
    args.out.mkdir(parents=True, exist_ok=True)
    env = {k:v for k,v in os.environ.items() if not k.startswith('FENB_REPLAY_')}
    env['PATH'] = str(args.ini.resolve().parent)+os.pathsep+env['PATH']
    env['FENB_REPLAY_THROUGHPUT'] = '1'
    if args.cpu is not None:
        env['FENB_REPLAY_CPU'] = str(args.cpu)
    if args.resident:
        env['FENB_REPLAY_RESIDENT'] = '1'
    order = ('B' if args.reverse else 'A')+str(views)
    env['FENB_REPLAY_ALTERNATE'] = order
    if args.profile:
        env['FENB_REPLAY_TRAIL_WARMUP'] = str(10*views)
    count = 4*args.blocks
    with tempfile.TemporaryDirectory(dir=args.out) as folder:
        root = Path(folder)
        (root/'mods').mkdir()
        shutil.copyfile(args.dll,root/'mods'/'FENB.dll')
        (root/'FENB.ini').write_bytes(ini)
        p = subprocess.run([args.exe.resolve(),args.tape.resolve(),str(count)],cwd=root,env=env,
                           stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=240,
                           creationflags=subprocess.CREATE_NO_WINDOW)
        log = p.stdout.decode(errors='replace')
        if (p.returncode or 'headless=1' not in log or 'mismatched=0' not in log or
                f'alternate={order} presents={(10+count)*views}' not in log or
                (args.resident and 'resident_versions=' not in log)):
            raise RuntimeError(log[-1200:])
        with (root/'frames.csv').open() as f:
            rows = list(csv.DictReader(f))
    if len(rows) != count:
        raise ValueError('Incomplete test')
    groups = {False:[],True:[]}
    for i, row in enumerate(rows):
        if int(row['iteration']) != i or int(row['views']) != views:
            raise ValueError('Invalid route')
        # The DLL counts presents including the first 10 warmup routes.
        batched = ((i+10) % 4 in (1,2)) != args.reverse
        groups[batched].append((float(row['route_ms'])/views, int(row['cycles'])/views))
    result = dict(views=views, resolution=[w,h], dll=sha(args.dll), tape=sha(args.tape), ini=sha(args.ini),
                  blocks=args.blocks, cpu=args.cpu, resident=args.resident, effects=not args.no_effects,
                  reverse=args.reverse, output=log, before=groups[False], after=groups[True])
    for key, column in [('frame_ms',0),('cycles',1)]:
        before, after = [[e[column] for e in groups[b]] for b in (False,True)]
        # Each pair of samples covers a symmetric block, cancelling linear drift.
        pairs = [(sum(before[i:i+2])/2,sum(after[i:i+2])/2) for i in range(0,len(before),2)]
        result[key] = dict(before=statistics.median(before), after=statistics.median(after),
                           median_saved=statistics.median(x-y for x,y in pairs),
                           percent=statistics.median(100*(1-y/x) for x,y in pairs),
                           wins=sum(y<x for x,y in pairs))
        print(key, result[key])
    (args.out/'report.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('tape','ini','exe','dll','out'):
        parser.add_argument(key,type=Path)
    parser.add_argument('--blocks',type=int,default=10,choices=range(1,101),metavar='1..100')
    parser.add_argument('--cpu',type=int,choices=range(32),metavar='0..31')
    for key in ('reverse','resident','no-effects','profile'):
        parser.add_argument('--'+key,action='store_true')
    run(parser.parse_args())
