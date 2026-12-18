#!/usr/bin/env python3
"""Independent deterministic-line qualification."""
import argparse
import json
import math
from pathlib import Path
import struct
import sys
import zipfile
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))


def clip_segment(a, b, extent, axes=range(3), depths=False):
    lo, hi = 0.0, 1.0
    lo_depth=hi_depth=None
    for axis in axes:
        for sign in (-1, 1):
            x, y = a[3]+sign*a[axis], b[3]+sign*b[axis]
            if x < 0 and y < 0:
                return None
            if x < 0:
                candidate=x/(x-y)
                if candidate>lo:
                    lo=candidate;lo_depth=(0.0 if sign==1 else 1.0) if axis==2 else None
            if y < 0:
                candidate=x/(x-y)
                if candidate<hi:
                    hi=candidate;hi_depth=(0.0 if sign==1 else 1.0) if axis==2 else None
    if lo > hi:
        return None
    def project(t):
        q = [x+t*(y-x) for x,y in zip(a,b)]
        if q[3] <= 0:
            raise RuntimeError('Unprojectable clipped endpoint')
        return tuple((q[i]/q[3]+1)*extent/2 for i in (0,1))
    result=(project(lo), project(hi))
    if depths:
        def depth(t):
            q=[x+t*(y-x) for x,y in zip(a,b)]
            return q[2]/q[3]*.5+.5
        return (*result,depth(lo) if lo_depth is None else lo_depth,depth(hi) if hi_depth is None else hi_depth)
    return result


def rectangle(a, b, width):
    dx, dy = b[0]-a[0], b[1]-a[1]
    length = math.hypot(dx, dy)
    if length == 0:
        return []
    nx, ny = -dy/length*width/2, dx/length*width/2
    return [(a[0]+nx,a[1]+ny),(b[0]+nx,b[1]+ny),
            (b[0]-nx,b[1]-ny),(a[0]-nx,a[1]-ny)]


def cut(polygon, axis, bound, sign):
    if not polygon:
        return []
    result = []
    previous = polygon[-1]
    before = (previous[axis]-bound)*sign
    for point in polygon:
        after = (point[axis]-bound)*sign
        if (before >= 0) != (after >= 0):
            t = before/(before-after)
            result.append(tuple(p+t*(q-p) for p,q in zip(previous,point)))
        if after >= 0:
            result.append(point)
        previous, before = point, after
    return result


def pixel_area(polygon, x, y):
    for axis,bound,sign in ((0,x,1),(0,x+1,-1),(1,y,1),(1,y+1,-1)):
        polygon = cut(polygon,axis,bound,sign)
    if not polygon:
        return 0.0
    return min(1.0,abs(sum(p[0]*polygon[(i+1)%len(polygon)][1]-p[1]*polygon[(i+1)%len(polygon)][0]
                           for i,p in enumerate(polygon)))/2)


def self_check():
    # Known box and diagonal strip intersections, independent of the driver.
    box=rectangle((2,3.5),(6,3.5),1)
    if abs(pixel_area(box,3,3)-1)>1e-12 or pixel_area(box,3,2)!=0:
        raise RuntimeError('Unit box coverage self-check failed')
    diagonal=rectangle((2,2),(6,6),1)
    expected=1-(1-1/math.sqrt(2))**2
    if abs(pixel_area(diagonal,3,3)-expected)>1e-12:
        raise RuntimeError('Diagonal strip coverage self-check failed')
    if abs(sum(pixel_area(diagonal,x,y) for y in range(8) for x in range(8))-math.sqrt(32))>1e-10:
        raise RuntimeError('Coverage conservation self-check failed')
    clipped=clip_segment((0,0,-2,1),(0,0,0,1),64)
    if clipped != ((32.0,32.0),(32.0,32.0)):
        raise RuntimeError('Homogeneous near clipping self-check failed')


def analyze_contract(directory, metadata_name='cases.json'):
    metadata=json.loads((directory/metadata_name).read_text())
    results=[]
    for case in metadata['cases']:
        extent=case['extent']
        shapes=[]
        for segment in case['segments']:
            clipped=clip_segment(segment['a'],segment['b'],extent,axes=(2,),depths=True)
            if clipped:
                a,b,z0,z1=clipped
                shapes.append((segment,a,b,z0,z1,rectangle(a,b,segment['width'])))
        data=(directory/case['file']).read_bytes()
        if len(data)!=extent*extent*24:
            raise RuntimeError('Invalid deterministic line readback length')
        max_color=max_depth=0.0
        ids=0
        for i,pixel in enumerate(struct.iter_unpack('<4fif',data)):
            if not all(math.isfinite(v) for v in (*pixel[:4],pixel[5])):
                raise RuntimeError('Nonfinite line readback')
            x,y=i%extent,i//extent
            color=[0.0]*4;entity=-1;depth=1.0
            clip=case['clip']
            inside=clip[2]<0 or (clip[0]<=x+.5<clip[0]+clip[2] and clip[1]<=y+.5<clip[1]+clip[3])
            if inside:
                for segment,a,b,z0,z1,polygon in shapes:
                    coverage=pixel_area(polygon,x,y)
                    alpha=max(0,min(1,segment['color'][3]))*coverage
                    if coverage<=1e-6 or alpha<=0:
                        continue
                    dx,dy=b[0]-a[0],b[1]-a[1]
                    length2=dx*dx+dy*dy
                    if length2==0:
                        continue
                    t=max(0,min(1,((x+.5-a[0])*dx+(y+.5-a[1])*dy)/length2))
                    z=z0+(z1-z0)*t
                    if case['depth'] and z>=depth:
                        continue
                    color=[segment['color'][c]*alpha+color[c]*(1-alpha) for c in range(3)]+[alpha+color[3]*(1-alpha)]
                    if segment['picking']:
                        entity=segment['id']
                    if case['depth']:
                        depth=z
            max_color=max(max_color,*(abs(c-v) for c,v in zip(color,pixel[:4])))
            max_depth=max(max_depth,abs(depth-pixel[5]))
            ids+=entity!=pixel[4]
        results.append(dict(name=case['name'],file=case['file'],pixels=extent*extent,
                            maxColorError=max_color,maxDepthError=max_depth,idMismatches=ids,
                            verdict='PASS' if max_color<=2e-5 and max_depth<=1e-6 and ids==0 else 'FAIL'))
    return dict(verdict='PASS' if all(r['verdict']=='PASS' for r in results) else 'FAIL',
                contract=metadata['contract'],cases=results)


def qualify(native):
    self_check()
    from macos.metal_m3 import compare
    metadata_path = native/'line-cases.json'
    metadata=json.loads(metadata_path.read_text())
    with zipfile.ZipFile(Path(__file__).resolve().parents[2]/'tests/fixtures/renderer2d-lines-v1.zip') as archive:
        reference=zipfile.Path(archive)
        if (reference/'cases.json').read_bytes()!=metadata_path.read_bytes():
            raise RuntimeError('Frozen line input cases changed; requires explicit reference review')
        comparisons={case['file']:compare(native/case['file'],reference/case['file']) for case in metadata['cases']}
    independent=analyze_contract(native,'line-cases.json')
    return dict(verdict='PASS' if independent['verdict']=='PASS' and all(
        r['verdict']=='PASS' for r in comparisons.values()) else 'FAIL',
        metal=independent,references=comparisons)


def main():
    self_check()
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--captures',required=True,type=Path,help='Existing metal_m3.py output directory')
    args=parser.parse_args()
    result=qualify(args.captures/'metal')
    (args.captures/'lines-results.json').write_text(json.dumps(result,indent=2)+'\n')
    print('Independent coverage/depth/IDs and frozen line reference:',result['verdict'])
    if result['verdict']!='PASS':
        raise RuntimeError('Line qualification failed; see lines-results.json')


if __name__=='__main__':
    main()
