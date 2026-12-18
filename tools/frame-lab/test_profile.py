"""Synthetic tests for the profile decoder. No game or graphics device required."""
import tempfile
from pathlib import Path
from analyze import (HEADER, ROW, COLUMNS, FX, FOCUS, TAPE, SAMPLE, WARM,
                     summarize)


def frame(n, t, flags=FOCUS, wall=10000, **kw):
    d=dict(frame=n,ms=t,wallUs=wall,flags=flags,cpuUs=wall-100,validMask=1,**kw)
    return ROW.pack(*(d.get(k,0) for k in COLUMNS))


def check():
    frames = [
        frame(1,100,FOCUS|WARM),frame(2,1200,0),frame(3,1800,FOCUS|TAPE,500000,tapeFrame=1),
        frame(4,2000,FOCUS|WARM,80000),frame(5,2500,FOCUS,poseTicks=1250),
        frame(6,2700,FOCUS|SAMPLE,cost_fans=250),frame(7,3010,FOCUS|FX,20000,
            worldGpuUs=8000,postGpuUs=2500,overlayGpuUs=500,gpuUs=11000)]
    with tempfile.TemporaryDirectory() as d:
        path=Path(d)/'profile.bin'
        raw=HEADER.pack(0x31424c46,ROW.size,len(frames),1,10000000)+b''.join(frames)
        path.write_bytes(raw)
        s=summarize(path)
        assert s['usable']==3 and s['off']['fps']==100 and s['on']['fps']==50
        assert s['off']['gpuSpanMs'] is None and s['on']['gpuSplitMs']['post']==2.5
        assert s['off']['renderObject']['estimatedMs']['fans']==.25
        assert s['off']['nestedMs']['pose']==.062
        assert s['capture'][0]['index']==1 and summarize(path,True)['usable']==4
        path.write_bytes(raw[:-1])
        try:
            summarize(path)
        except ValueError:
            return
        raise AssertionError('truncated profile accepted')


if __name__ == '__main__':
    check()
    print('PASS profile selection, GPU split, nested CPU, capture and truncation')
