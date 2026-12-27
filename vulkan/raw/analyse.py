"""Verify complete tvksteps pixel replies before accepting a clear or draw."""
import argparse
import json
from pathlib import Path
import struct

BLUE, RED = 0xff0000ff, 0xffff0000


def readback(reply):
    pieces = reply['pieces']
    if reply['class'] != 0 or reply['flags'] not in (0,1) or not isinstance(pieces,list) or len(pieces)!=256:
        raise ValueError('need 256 read-only rows')
    pixels = []
    for y,row in enumerate(pieces):
        words = row['results']
        if (row['piece']!=y or row['reason']!='ok' or row['done']!=256 or row['index']!=256
                or row['before'] or row['after'] or row['cleanup'] or len(words)!=256
                or any(type(v) is not int or not 0<=v<=0xffffffff for v in words)):
            raise ValueError(f'bad or incomplete row {y}')
        pixels.extend(words)
    return pixels


def classify(x,y):
    # Window coordinates, independent of the generator. Positive signed area inside.
    points = [(32,32),(224,32),(128,224)]
    inside,edge = True,False
    for (a,b),(c,d) in zip(points,points[1:]+points[:1]):
        u,v = c-a,d-b
        dx,dy = x+0.5-a,y+0.5-b
        inside &= u*dy>=v*dx
        t = min(1,max(0,(dx*u+dy*v)/(u*u+v*v)))
        edge |= (dx-u*t)**2+(dy-v*t)**2 <= 1
    return ('edge' if edge else 'interior' if inside else 'exterior'), RED if inside else BLUE


def compare(pixels,clear=False):
    if len(pixels)!=65536:
        raise ValueError('wrong pixel count')
    counts = dict(interior=0,exterior=0,edge=0,exact=0,tolerated=0,failed=0)
    for i,actual in enumerate(pixels):
        area,want = ('exterior',BLUE) if clear else classify(i%256,i//256)
        counts[area] += 1
        if actual==want:
            counts['exact'] += 1
        elif area=='edge' and actual in (BLUE,RED):
            counts['tolerated'] += 1
        else:
            counts['failed'] += 1
    return counts


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('json',type=Path)
    parser.add_argument('--clear',action='store_true')
    parser.add_argument('-o',type=Path,help='new raw BGRA file, defaults to input with .bgra suffix')
    args = parser.parse_args()
    pixels = readback(json.loads(args.json.read_bytes()))
    with (args.o or args.json.with_suffix('.bgra')).open('xb') as f:
        f.write(struct.pack('<65536I',*pixels))
    counts = compare(pixels,args.clear)
    print(json.dumps(counts))
    return int(counts['failed']!=0)


if __name__=='__main__':
    raise SystemExit(main())

