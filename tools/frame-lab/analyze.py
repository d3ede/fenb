"""Read bounded FENB-profile.bin files. Output compact JSON, no process access."""
import argparse
import collections
import json
import math
from pathlib import Path
import statistics
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from frame_history import FIELDS, PHASES, OBJECT_GROUPS

BASE = ['frame', *FIELDS]
DRAW = ('wallUs ms flags gpuUs worldGpuUs overlayGpuUs targets offscreen screen '
        'terrain rigid programmable fans other triangles worldCalls renderStates binds '
        'constants transforms layouts poses poseHits queued accepted scopes tapeFrame '
        'dirX dirY dirZ poseTicks poseSamples postGpuUs postTicks offscreenTicks').split()
TIMES = ['cost_' + g for g in OBJECT_GROUPS]
COLUMNS = BASE + DRAW + ['calls_' + g for g in OBJECT_GROUPS] + TIMES
HEADER = struct.Struct('<5I')
ROW = struct.Struct('<' + str(len(BASE)+27) + 'I3f31I')
assert len(COLUMNS)*4 == ROW.size
FOCUS, FX, TAPE, SAMPLE, VIEW, WARM, WRITE, INVALID = (1 << i for i in range(8))


def read(path):
    if path.stat().st_size > 16_384*ROW.size + HEADER.size:
        raise ValueError('Profile too large')
    data = path.read_bytes()
    signature, size, count, pid, hz = HEADER.unpack_from(data)
    if (signature != 0x31424c46 or size != ROW.size or not hz or not count
            or len(data) != HEADER.size+size*count):
        raise ValueError('Truncated or unsupported profile')
    for values in ROW.iter_unpack(data[HEADER.size:]):
        row = dict(zip(COLUMNS, values))
        for key in ('pose', 'post', 'offscreen'):
            row[key+'Us'] = row[key+'Ticks']*1e6/hz
        if row['flags'] & VIEW:
            x,y,z = [row['dir'+axis] for axis in 'XYZ']
            if .9 < x*x+y*y+z*z < 1.1:
                row['sector'] = int((math.degrees(math.atan2(x,z))+22.5)%360//45)*45
        yield row


def ms(x):
    return round(x/1000, 3)


def avg(rows, key):
    return statistics.fmean(r[key] for r in rows)


def describe(rows):
    if not rows:
        return None
    wall = sorted(r['wallUs'] for r in rows)
    costs = sorted(((ms(avg(rows, k+'Us')), k) for k in PHASES), reverse=True)
    timed = [r for r in rows if sum(r[k] for k in TIMES)]
    gpu = [r for r in rows if r['gpuUs']]
    split = [r for r in gpu if r['worldGpuUs']]
    cpu = [r for r in rows if r['validMask'] & 1]
    result = dict(frames=len(rows), fps=round(1e6/statistics.fmean(wall),2),
                  frameMs={str(p):ms(wall[math.ceil(p*len(wall)/100)-1]) for p in (50,95,99,100)},
                  overMs={str(p):sum(t>p*1000 for t in wall) for p in (16.67,25,50,100)},
                  phasesMs={k:t for t,k in costs if t},
                  cpuMs=ms(avg(cpu,'cpuUs')) if cpu else None,
                  gpuSamples=len(gpu), gpuSpanMs=ms(avg(gpu,'gpuUs')) if gpu else None,
                  gpuSplitSamples=len(split),
                  gpuSplitMs={k:ms(avg(split,k+'GpuUs')) for k in ('world','post','overlay')} if split else None,
                  nestedMs={k:ms(avg(rows,k+'Us')) for k in ('pose','post','offscreen')},
                  counts={k:round(avg(rows,k),1) for k in DRAW[6:26]+['sortItems','worldSteps','animations','poseSamples']})
    if timed:
        result['renderObject'] = dict(sampledFrames=len(timed), estimatedMs={
            k:ms(avg(timed,'cost_'+k)) for k in OBJECT_GROUPS})
    return result


def summarize(path, hidden=False):
    data = list(read(path))
    # Do not let the capture or the next few simulation catch-up steps
    # contaminate production timing. Replay has no foreground window.
    valid = []
    after = 500
    for r in data:
        if r['flags'] & TAPE:
            after = r['ms'] + 500
        if not hidden and (not r['flags'] & FOCUS or r['flags'] & WARM):
            continue
        if r['wallUs'] and r['ms'] >= after and not r['flags'] & (TAPE|INVALID|WRITE):
            valid.append(r)
    out = dict(rows=len(data), usable=len(valid), hiddenAllowed=hidden,
               capture=[dict(index=r['tapeFrame'], time=r['ms'], sector=r.get('sector'),
                             terrain=r['terrain'], rigid=r['rigid'], programmable=r['programmable'],
                             particles=r['fans']) for r in data if r['flags'] & TAPE])
    for enabled in (False,True):
        rows = [r for r in valid if bool(r['flags'] & FX)==enabled]
        if not rows:
            continue
        plain = [r for r in rows if not r['flags'] & SAMPLE]
        group = out['on' if enabled else 'off'] = describe(rows)
        group['fpsWithoutDetailedSampling'] = describe(plain)['fps'] if plain else None
        sectors = collections.defaultdict(list)
        for r in plain:
            sectors[r.get('sector','unknown')].append(r)
        group['directions'] = {}
        for angle,part in sectors.items():
            if len(part)<12:
                continue
            group['directions'][angle]=dict(frames=len(part),fps=round(1e6/avg(part,'wallUs'),2),
                cpuMs=ms(avg(part,'cpuUs')),gatherMs=ms(avg(part,'gatherUs')),
                **{k:round(avg(part,k)) for k in ('terrain','rigid','programmable','offscreen','fans','screen','sortItems')})
        group['worst'] = []
        for r in sorted(plain,key=lambda r:r['wallUs'],reverse=True)[:6]:
            group['worst'].append(dict(atMs=r['ms'],wallMs=ms(r['wallUs']),
                main=max(PHASES,key=lambda k:r[k+'Us']),readBytes=r['frameReadBytes'],
                worldSteps=r['worldSteps'],gpuSpanMs=ms(r['gpuUs']) or None))
    return out


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('file',type=Path)
    parser.add_argument('--hidden',action='store_true',help='include background rows for the hidden lab')
    args=parser.parse_args()
    print(json.dumps(summarize(args.file,args.hidden),indent=2))
