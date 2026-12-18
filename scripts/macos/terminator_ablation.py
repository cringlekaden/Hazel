#!/usr/bin/env python3
"""Evaluate the analytic smooth-horizon IBL ablation."""
import argparse
import json
import math
from pathlib import Path


def analytic():
    def dot(a, b):
        return sum(x*y for x, y in zip(a, b))
    def unit(a):
        return tuple(x/math.sqrt(dot(a, a)) for x in a)
    def reflection(n, v):
        return tuple(2*dot(n, v)*x-y for x, y in zip(n, v))
    def resolve(n, g, v):
        c = dot(n, g)
        if dot(g, v) <= 0 or c > 0 and dot(reflection(n, v), g) >= 0:
            return n
        t = unit(tuple(x-c*y for x, y in zip(n, g)))
        lo, hi = 0, min(math.acos(max(-1, min(1, c))), math.pi/2)
        for _ in range(64):
            mid = (lo+hi)/2
            q = tuple(x*math.cos(mid)+y*math.sin(mid) for x, y in zip(g, t))
            if dot(reflection(q, v), g) >= 0:
                lo = mid
            else:
                hi = mid
        return unit(tuple(x*math.cos(lo)+y*math.sin(lo) for x, y in zip(g, t)))
    n, g, v = unit((-.1, 0, 1)), (0, 0, 1), unit((1, 0, .02))
    result = {}
    for name, horizon in [('baseline', g), ('resolve-only', n), ('separated', g)]:
        q = resolve(n, horizon, v)
        result[name] = dict(normal=q, nv=dot(q, v), reflectionGeometryCosine=dot(reflection(q, v), g))
    assert result['resolve-only']['reflectionGeometryCosine'] < -.17
    assert result['separated']['nv'] > 0
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output/'results.json').write_text(json.dumps({'analytic':analytic()}, indent=2)+'\n')


if __name__ == '__main__':
    main()
