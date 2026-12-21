"""Small independent binary64 single-scatter witness. No renderer, host or LUT.

Run python3 -B check.py [measured.csv]. Input cases are in sibling rays.csv.
The optional engine CSV appends tr,tg,tb,lr,lg,lb. T is sun transmittance
including Earth blockage. L is linear sky radiance, no disk or ground bounce.
"""
import argparse
import csv
from functools import lru_cache
import json
import math
from math import cos, exp, hypot, pi, radians, sin, sqrt
from pathlib import Path

R, HEIGHT, TOP = 6360.0, 0.002, 100.0   # km
AIR = (0.005802, 0.013558, 0.033100)   # per km
OZONE = (0.000650, 0.001881, 0.000085)
DUST, ALBEDO, G = 0.00444, 0.90, 0.80
TOA = 6.0
BLACK = (0.0, 0.0, 0.0)
KEYS = ('haze', 'sun_deg', 'view_deg', 'az_deg')
VALUES = ('tr', 'tg', 'tb', 'lr', 'lg', 'lb')


@lru_cache(None)
def quadrature(n):
    """Roots and weights for the Legendre rule, mapped to the unit interval."""
    pairs = []
    for i in range(1, n + 1):
        x = cos(pi * (i - .25) / (n + .5))
        for _ in range(24):
            last, poly = 0.0, 1.0
            for k in range(1, n + 1):
                last, poly = poly, ((2*k-1)*x*poly - (k-1)*last) / k
            derivative = n * (last - x*poly) / (1 - x*x)
            dx = poly / derivative
            if abs(dx) < 2e-16:
                break
            x -= dx
        pairs.append(((x+1)/2, 1 / ((1 - x*x)*derivative*derivative)))
    return pairs


def roots(a, b, c):
    """Real solutions of a t² + 2 b t + c = 0, stable for grazing rays."""
    if not a:
        return [] if not b else [-c/(2*b)]
    disc = b*b - a*c
    if disc < 0:
        return []
    q = -b - math.copysign(sqrt(disc), b)
    return [q/a, c/q] if q else [0.0]


def ray(radius, projection):
    """Return first boundary distance and whether the planet occludes space."""
    if projection < 0:
        ground = roots(1.0, projection, (radius-R)*(radius+R))
        if ground:
            return min(ground), True
    return max(roots(1.0, projection, (radius-R-TOP)*(radius+R+TOP))), False


def segments(radius, projection, end, cuts=()):
    # Integrate separately across the ozone profile corners and tangent.
    points = list(cuts) + [-projection]
    for h in (1, 4, 10, 25, 40):
        points.extend(roots(1., projection, (radius-R-h)*(radius+R+h)))
    distances = [0.0] + sorted(x for x in points if 0 < x < end) + [end]
    return zip(distances, distances[1:])


def radius_at(r, b, t):
    return sqrt(r*r + t*(2*b+t))


def transmission(r, b, end, haze, n):
    air = dust = ozone = 0.
    for start, stop in segments(r, b, end):
        span = stop-start
        for u, weight in quadrature(n):
            h = radius_at(r, b, start + u*span) - R
            ds = span * weight
            air += ds * exp(-h/8)
            dust += ds * exp(-h/1.2)
            ozone += ds * max(0., 1.-abs(h-25.)/15.)
    return tuple(exp(-air*a - dust*DUST*haze - ozone*o) for a, o in zip(AIR, OZONE))


def sunlight(r, b, haze, n):
    distance, blocked = ray(r, b)
    return BLACK if blocked else transmission(r, b, distance, haze, n)


def phases(mu):
    return (3*(1+mu*mu)/(16*pi),
            (1-G*G)/(4*pi*(1+G*G-2*G*mu)**1.5))


def evaluate(case, n):
    haze, el, view, azimuth = case
    sun, altitude, az = map(radians, (el, view, azimuth))
    r = R + HEIGHT
    a, b = r*sin(altitude), r*sin(sun)
    mu = sin(altitude)*sin(sun) + cos(altitude)*cos(sun)*cos(az)
    end, _ = ray(r, a)
    pr, pm = phases(mu)
    # Distance squared to the solar axis minus R² vanishes at shadow edges.
    # Further split where the slant sun path grazes an ozone layer corner.
    edges = []
    for h in (0., 10., 25., 40.):
        edges.extend(roots(1.-mu*mu, a-mu*b, (r-R-h)*(r+R+h)-b*b))
    light = [0., 0., 0.]
    for start, stop in segments(r, a, end, edges):
        span = stop-start
        for u, weight in quadrature(n):
            d = start + u*span
            q = radius_at(r, a, d)
            direct = sunlight(q, b+d*mu, haze, n)
            if direct == BLACK:
                continue
            back = transmission(r, a, d, haze, n)
            air = pr * exp((R-q)/8.)
            dust = pm * exp((R-q)/1.2) * haze * DUST * ALBEDO
            for c in range(3):
                light[c] += TOA*weight*span*direct[c]*back[c]*(AIR[c]*air+dust)
    return sunlight(r, b, haze, n) + tuple(light)


def validate(result):
    if not all(math.isfinite(v) and v >= 0 for v in result) or max(result[:3]) > 1:
        raise ValueError(f'Invalid optical output {result}')


def controls():
    r = R+HEIGHT
    tangent = -math.acos(R/r)
    if ray(r, r*sin(tangent-1e-8))[1] is False or ray(r, r*sin(tangent+1e-8))[1]:
        raise ValueError('Grazing visibility error')
    if abs(ray(r, -r)[0]-HEIGHT) > 1e-11:
        raise ValueError('Nadir intersection error')
    phase = [sum(4*pi*w*phases(2*x-1)[i] for x, w in quadrature(96)) for i in range(2)]
    if max(abs(p-1) for p in phase) > 1e-10:
        raise ValueError('Phase normalization error')
    target = r*sin(radians(1.0))
    length, _ = ray(r, target)
    ts = [transmission(r, target, length*i/24, 1., 16) for i in range(25)]
    if any(not 0 <= y <= x+1e-11 <= 1+1e-11 for lo, hi in zip(ts, ts[1:])
           for x,y in zip(lo, hi)):
        raise ValueError('Transmittance is out of bounds or increasing')
    overhead = sunlight(r, r, 1., 16)
    analytic = [exp(-a*8*(exp(-HEIGHT/8)-exp(-TOP/8)) -
                    DUST*1.2*(exp(-HEIGHT/1.2)-exp(-TOP/1.2)) - 15*o)
                for a, o in zip(AIR, OZONE)]
    zenith_error = max(abs(x-y) for x,y in zip(analytic, overhead))
    if zenith_error > 1e-10 or ts[-1][0]/ts[-1][2] <= overhead[0]/overhead[2]:
        raise ValueError('Vertical slant depth or low sun color error')
    return {'phase_solid_angle_integrals': phase, 'zenith_analytic_max_abs': zenith_error,
            'ground_contact_degrees': math.degrees(tangent),
            'monotone_slant_samples': len(ts), 'one_degree_T': ts[-1], 'vertical_T': overhead}


def read_csv(path, columns):
    with path.open(newline='') as f:
        reader = csv.reader(f)
        if tuple(next(reader)) != columns:
            raise ValueError(f'Expected columns {columns}')
        rows = [tuple(map(float, row)) for row in reader if row]
    if not rows or any(len(row) != len(columns) for row in rows):
        raise ValueError('Incomplete CSV')
    return rows


def stats(pairs, start, cases):
    data = []
    rel = []
    for j, (expected, actual) in enumerate(pairs):
        channels = range(start, start+3)
        peak = max(expected[i] for i in channels)
        err = max(abs(expected[i]-actual[i]) for i in channels)
        if peak >= .001:
            rel.append((err/peak, j))
        data.extend((abs(expected[i]-actual[i]), j, i) for i in channels)
    residual, j, i = max(data)
    relative, k = max(rel)
    return {'max_abs': residual, 'channel': VALUES[i], 'case': cases[j],
            'expected': pairs[j][0][i], 'actual': pairs[j][1][i],
            'rms': sqrt(sum(e*e for e, _, _ in data)/len(data)),
            'max_relative_rgb_inf_above_1e-3': relative, 'relative_case': cases[k]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('engine', type=Path, nargs='?')
    args = parser.parse_args()
    cases = read_csv(Path(__file__).with_name('rays.csv'), KEYS)
    report = {'scope': 'Unitless T with solid Earth, single scattering L at 2 m, no surface or disk',
              'input': KEYS, 'output': VALUES, 'oracle_checks': controls(), 'rays': len(cases)}
    expected = [evaluate(c, 36) for c in cases]
    for row in expected:
        validate(row)
    report['oracle_20_vs_36_nodes_per_segment'] = convergence = {}
    pairs = list(zip(expected, [evaluate(c, 20) for c in cases]))
    for name, start in [('T', 0), ('L', 3)]:
        convergence[name] = stats(pairs, start, cases)
        if convergence[name]['max_abs'] > 1e-5:
            raise ValueError(convergence)
    if args.engine:
        rows = read_csv(args.engine, KEYS + VALUES)
        if len(rows) != len(cases):
            raise ValueError('Mismatch in number of measured rays')
        for case, row in zip(cases, rows):
            if not all(math.isclose(x,y,abs_tol=1e-5,rel_tol=1e-6) for x,y in zip(case,row)):
                raise ValueError(f'Mismatched case {case} vs {row[:4]}')
            validate(row[4:])
        pairs = list(zip(expected, [row[4:] for row in rows]))
        report['engine_residual'] = {name: stats(pairs, start, cases)
                                     for name, start in [('T', 0), ('L', 3)]}
    report['samples'] = [{'input': c, 'reference': result,
                          **({'measured': rows[i][4:]} if args.engine else {})}
                         for i, (c, result) in enumerate(zip(cases, expected))]
    print(json.dumps(report, allow_nan=False, indent=2))


if __name__ == '__main__':
    main()
