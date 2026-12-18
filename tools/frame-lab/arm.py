"""Request a bounded local capture after the player enters the world."""
import argparse
from pathlib import Path
import shutil


def arm(root, seconds, views, interval):
    if not (1 <= seconds <= 90 and 0 <= views <= 10 and 250 <= interval <= 5000):
        raise ValueError('Invalid duration, view count or interval')
    if not (root/'mods/FENB.dll').is_file():
        raise FileNotFoundError('Expected the lab DLL in mods')
    names = ['profile.once','profile.tmp','profile.bin']
    if views:
        names += ['record.once','scene.tmp','scene.bin','scene.status']
    busy = [s for s in names if (root/('FENB-'+s)).exists()]
    if busy:
        raise FileExistsError('Archive prior results before arming: '+', '.join(busy))
    if shutil.disk_usage(root).free < (768 if views else 32) << 20:
        raise OSError('Insufficient free space')
    # Publish each request only after its complete ASCII payload is on disk.
    # Windows rename will not overwrite a request from another operator.
    for name,value in [('profile', str(seconds)),('record', f'{views} {interval}')]:
        if name == 'record' and not views:
            break
        temp=root/f'FENB-{name}.arming'
        with temp.open('x',encoding='ascii') as f:
            f.write(value+'\n')
        temp.rename(root/f'FENB-{name}.once')


if __name__ == '__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('client',type=Path)
    p.add_argument('--seconds',type=int,default=45)
    p.add_argument('--views',type=int,default=6,help='zero requests timing only')
    p.add_argument('--interval',type=int,default=1600,help='milliseconds between captures')
    args=p.parse_args()
    arm(args.client,args.seconds,args.views,args.interval)
    print('Requested',args.seconds,'seconds and',args.views,'scene views')
