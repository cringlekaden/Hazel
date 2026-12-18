"""Audit Release Nutella raster presentation logs. Run in an isolated profile with
HAZEL_METAL_TRACE=1 HAZEL_PAVILION_AUDIT=1 HAZEL_SMOKE_FRAMES=680 and --smoke-test.
Use a separate launch without readback or validation for each timing sample.
"""
import argparse
import json
import math
import re
from pathlib import Path


def stats(samples):
    values = sorted(samples)
    if not values or not all(map(math.isfinite, values)):
        raise ValueError("Empty or invalid samples")
    return dict(n=len(values), **{k: round(values[math.ceil(p*len(values))-1], 5)
                                for k, p in [('p50', .5), ('p95', .95), ('p99', .99), ('max', 1)]})


def rows(lines, prefix):
    for line in lines:
        if line.startswith(prefix+' '):
            yield dict(re.findall(r'(\w+)=([^\s]+)', line))


def unique(lines, prefix, key='frame'):
    result = {}
    for row in rows(lines, prefix):
        serial = int(row[key])
        if serial in result:
            raise ValueError(f"Duplicate {prefix} serial {serial}")
        result[serial] = row
    return result


def audit(lines, hz=60, warmup=60, count=600):
    if not math.isfinite(hz) or hz <= 0 or count < 1 or warmup < 1:
        raise ValueError('Invalid refresh rate or window')
    schedule = unique(lines, 'PAV_SCHEDULE', 'serial')
    gpu = unique(lines, 'M1_FEEDBACK')
    submitted = unique(lines, 'M1_SUBMIT')
    callbacks = unique(lines, 'M1_PRESENT')
    final, = rows(lines, 'METAL_FINAL')
    serials = list(range(1, len(submitted)+1))
    if not serials or any(set(d) != set(serials) for d in (gpu, submitted, schedule, callbacks)):
        raise ValueError('Incomplete raster submission, feedback or display correspondence')
    if (int(final['submitted']) != len(serials) or final['submitted'] != final['completed'] or
            any(int(final[k]) for k in ('errors', 'live_attachment_generations', 'pending_bytes'))):
        raise ValueError('Unclean drain')
    attempts = list(rows(lines, 'PLAYER_TICK'))
    tick, last = {}, 0
    for i, a in enumerate(attempts):
        serial = int(a['serial'])
        if int(a['tick']) != i+1 or serial not in (last, last+1):
            raise ValueError('Invalid CPU tick or non-raster serial')
        if serial != last:
            tick[serial] = a
            last = serial
    if last != len(serials):
        raise ValueError('Incomplete CPU trace')
    stamps = [float(callbacks[i]['timestamp']) for i in serials]
    positive = [s for s in stamps if s > 0]
    if any(not math.isfinite(s) or s < 0 for s in stamps) or positive != sorted(positive):
        raise ValueError('Invalid display time or serial order')
    fresh = []
    measured = {}
    for i, stamp in zip(serials, stamps):
        a = schedule[i]
        times = [float(a[k]) for k in ('start', 'poll_end', 'drawable_end', 'prepare_end',
                                       'encode_end', 'commit_start', 'commit_end', 'end')]
        start, end = float(gpu[i]['gpu_start']), float(gpu[i]['gpu_end'])
        if not (0 < start < end and 0 < times[0] and times == sorted(times)
                and all(map(math.isfinite, [start, end, *times]))):
            raise ValueError(f'Invalid interval at serial {i}')
        if not stamp or (fresh and fresh[-1][1] == stamp):
            continue
        acquire = 1000*(times[2]-times[1])
        wall = float(tick[i]['wall_ms'])
        if not math.isfinite(wall) or wall < acquire - .001:
            raise ValueError(f'Invalid host interval at serial {i}')
        measured[i] = dict(wall=wall, cpuExceptAcquire=wall-acquire, acquire=acquire,
                           gpu=1000*(end-start), commit=1000*(times[6]-times[5]),
                           queueToGPU=1000*(start-times[5]), submit=float(submitted[i]['cpu_ms']),
                           toDisplay=1000*(stamp-times[0]), native=int(tick[i]['native']))
        fresh.append((i, stamp))
    if len(fresh) < warmup+count:
        raise ValueError('Insufficient distinct positive presentations')
    window = fresh[warmup:warmup+count]
    previous = fresh[warmup-1][1]
    gaps = [1000*(b[1]-a[1]) for a, b in zip(fresh[warmup-1:], window)]
    record = {k: stats(measured[i][k] for i, _ in window) for k in measured[window[0][0]]}
    worst = window[gaps.index(max(gaps))][0]
    return dict(first=fresh[0], ticks=len(attempts), submitted=len(serials), zeros=stamps.count(0),
                repeats=len(positive)-len(fresh), distinct=len(fresh), skipped=len(attempts)-last,
                reasons={k: int(attempts[-1][k]) for k in ('busy', 'hidden', 'unavailable')},
                fps=count/(window[-1][1]-previous), gap=stats(gaps),
                missed=sum(max(0, round(g*hz/1000)-1) for g in gaps),
                worst=[worst, measured[worst]], span=[window[0][0],window[-1][0]],
                nativeEnds=[measured[window[i][0]]['native'] for i in (0,-1)], drain=final, **record)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--hz',type=float,default=60)
    args = parser.parse_args()
    print(json.dumps(audit(args.log.read_text().splitlines(),args.hz),indent=2))
