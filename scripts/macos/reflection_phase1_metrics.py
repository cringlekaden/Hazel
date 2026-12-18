#!/usr/bin/env python3
"""Compare hierarchical SSR with a pinned fixed-step control and FP64 geometry."""
import argparse
from collections import Counter, defaultdict
import csv
import json
from pathlib import Path
import sys

import numpy as np

import reflection_phase0_metrics as phase0


def project(points, vp, extent):
    clip = np.einsum('...j,ij->...i', points, vp[:, :3]) + vp[:, 3]
    with np.errstate(divide='ignore', invalid='ignore'):
        ndc = clip[..., :3] / clip[..., 3:]
    return (ndc[..., :2] * .5 + .5) * extent, clip[..., 3]


def intersects_blocker(start, end):
    low = np.array([-.06, 1.5, -2.52])
    high = np.array([.22, 2.7, -2.50])
    direction = end - start
    parallel = np.abs(direction) < 1e-12
    outside = (parallel & ((start < low) | (start > high))).any(axis=-1)
    a = (low - start) / np.where(parallel, 1, direction)
    b = (high - start) / np.where(parallel, 1, direction)
    enter = np.where(parallel, -np.inf, np.minimum(a, b)).max(axis=-1)
    leave = np.where(parallel, np.inf, np.maximum(a, b)).min(axis=-1)
    return ~outside & (np.maximum(0, enter) <= np.minimum(1, leave))


def thin(baseline, candidate):
    width, height = 320, 180
    extent = np.array([width, height])
    x, y = np.meshgrid(np.arange(width), np.arange(height))
    ndc = (np.stack((x, y), axis=-1) + .5) * 2 / extent - 1
    results = defaultdict(Counter)
    with (baseline/'thin-poses.csv').open() as source:
        rows = list(csv.DictReader(source))
    if (candidate/'thin-poses.csv').read_bytes() != (baseline/'thin-poses.csv').read_bytes():
        raise ValueError('Thin-stripe camera and motion controls differ')
    for row in rows:
        projection = 'ortho' if int(row['projection']) else 'perspective'
        stem = f"{projection}-thin-{row['pose']}"
        vp = phase0.matrix(row)
        inverse = np.linalg.inv(vp)
        left = float(row['left'])
        images = {
            label: [phase0.raw(folder, stem+suffix, width, height) for suffix in ('', '-hit', '-status')]
            for label, folder in (('baseline', baseline), ('hierarchy', candidate))
        }
        ref = images['baseline'][0]
        for frame in images['baseline'] + images['hierarchy']:
            if not np.array_equal(frame['id'], ref['id']) or not np.array_equal(frame['depth'], ref['depth']):
                raise ValueError('Thin-stripe opaque depth or ID coverage changed')

        def world(z):
            clip = np.concatenate((ndc, np.full((*x.shape, 1), z), np.ones((*x.shape, 1))), axis=-1)
            point = np.einsum('...j,ij->...i', clip, inverse)
            return point[..., :3] / point[..., 3:]

        near, far = world(-1), world(1)
        incident = far-near
        incident /= np.linalg.norm(incident, axis=-1)[...,None]
        ray = incident * [1, -1, 1]
        with np.errstate(divide='ignore', invalid='ignore'):
            receiver = near - incident * (near[..., 1] / incident[..., 1])[..., None]
            distance = (-3 - receiver[..., 2]) / ray[..., 2]
        on_floor = (ref['id'] == 1) & (distance > 0) & (distance < 13) & (ray[..., 1] > .12) & (ray[..., 2] < -.15)
        receiver, distance, ray = receiver[on_floor], distance[on_floor], ray[on_floor]
        hit = receiver + distance[...,None] * ray
        stripe = np.rint((hit[..., 0] - left) / .25)
        error = np.abs(hit[..., 0] - left - stripe*.25)
        expected = stripe.astype(np.int32) + 10
        wall = (hit[...,1] > .18) & (hit[...,1] < 2.22) & (hit[...,0] > left-.12) & (hit[...,0] < left+2.62)
        guards = wall & (error > .102)
        screen, front = project(hit, vp, extent)
        source_xy = np.clip(np.nan_to_num(screen, nan=0), 0, extent-1).astype(int)
        visible = (front > 0) & (screen >= .09*extent).all(axis=-1) & (screen <= .91*extent).all(axis=-1)
        visible &= ref['id'][source_xy[:,1],source_xy[:,0]] == expected
        supported = wall & (stripe >= 0) & (stripe < 11) & (error < .028) & visible
        supported &= ~intersects_blocker(receiver, hit)

        origin = receiver + [0, .005, 0]
        start, _ = project(origin, vp, extent)
        ray_end, _ = project(origin + 20*ray, vp, extent)
        wall_at, _ = project(hit + [0,.005,0], vp, extent)
        projected_length = np.abs(ray_end-start).max(axis=-1)
        projected_reach = np.minimum(projected_length, 1.5+55*np.clip(projected_length/56,1,2))
        in_reach = np.abs(wall_at-start).max(axis=-1) < projected_reach-.25
        gate = supported & in_reach
        data = results[projection]
        data.update(supported=int(supported.sum()), in_reach=int(gate.sum()), guarded_misses=int(guards.sum()))

        hits, raw_hits = {}, {}
        for label, (color, encoded_hit, status) in images.items():
            metadata = status['color'][on_floor]
            hit_info = encoded_hit['color'][on_floor]
            pieces = metadata[:, :2].astype(np.uint32)
            actual = (pieces[:,0] | (pieces[:,1] << 16)).view(np.int32)
            opaque = metadata[:,2] == 9
            raw_hits[label] = opaque & (actual == expected)
            hits[label] = raw_hits[label] & (hit_info[:,3] >= .01)
            data.update({
                label+'_correct': int((gate & hits[label]).sum()),
                label+'_raw_correct': int((gate & raw_hits[label]).sum()),
                label+'_wrong': int((gate & opaque & (actual != expected)).sum()),
                label+'_false_red': int((guards & (color['color'][on_floor,0]>.025)).sum()),
                label+'_exhausted': int((gate & (metadata[:,2] == 5)).sum())
            })
        data.update(
            misses=int((gate & ~hits['baseline']).sum()),
            recovered=int((gate & ~hits['baseline'] & hits['hierarchy']).sum()),
            lost=int((gate & hits['baseline'] & ~hits['hierarchy']).sum()),
            lost_raw=int((gate & raw_hits['baseline'] & ~raw_hits['hierarchy']).sum()))
        reasons = images['hierarchy'][2]['color'][on_floor,2]
        for reason in reasons[gate & raw_hits['baseline'] & ~raw_hits['hierarchy']]:
            data['lost_reason_'+str(int(reason))] += 1
    return results


def anchor_summary(folder):
    with (folder/'trace-anchors.csv').open() as source:
        result = defaultdict(lambda: defaultdict(list))
        for row in csv.DictReader(source):
            result[row['clip']][int(row['frame'])].append(row)
    report = {}
    for clip, frames in result.items():
        rows = [frames[i] for i in sorted(frames)]
        coverage = np.array([[float(x['coverage']) for x in frame] for frame in rows])
        support = np.array([[bool(int(x['supported'])) for x in frame] for frame in rows])
        ids = np.array([[int(x['source']) for x in frame] for frame in rows])
        visible = coverage >= .01
        shared = support[1:] & support[:-1]
        active = shared & (visible[1:] | visible[:-1])
        report[clip] = {
            'active_pairs': int(active.sum()),
            'coverage_flips': int(((visible[1:] != visible[:-1]) & active).sum()),
            'confident_identity_changes': int(((ids[1:] != ids[:-1]) & shared & visible[1:] & visible[:-1]).sum()),
            'confidence_delta_p95': float(np.quantile(np.abs(np.diff(coverage, axis=0))[active],.95)) if active.any() else None,
        }
    return report


def motion(baseline, candidate, reference, sweep=False, supported=None):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'examples/RenderingShowcase/tools'))
    from temporal_metrics import FLOOR_REGION, TOUR_REGIONS, gradient, load, measure

    report = {}
    regions = FLOOR_REGION if sweep else TOUR_REGIONS
    for clip, region in regions.items():
        expected = load(reference, clip, region, (540,960))
        y0,y1,x0,x1 = region
        box = (int(x0*960), int(y0*540), int(x1*960), int(y1*540))
        values = []
        if supported:
            x0,y0,x1,y1 = box
            mask = np.stack([phase0.raw(supported, f'{clip}-{1000+n}-trace1',960,540)['color'][::-1][y0:y1,x0:x1,3]>=.01
                             for n in range(len(expected))])
            whole = mask[:, :-1, :-1] & mask[:, 1:, :-1] & mask[:, :-1, 1:]
            reference_gradient = gradient(expected)
            edge = whole & (reference_gradient >= np.quantile(reference_gradient[whole], .95)) if whole.any() else whole
        for folder in (baseline, candidate):
            frame_name = 'floor' if sweep else clip
            ends = sorted(folder.glob(f'{frame_name}-*-ssr.ppm'))
            if len(ends) != len(expected):
                raise ValueError(f'{clip}: mismatched frame counts {len(ends)} and {len(expected)}')
            from PIL import Image
            luma = []
            for path in ends:
                with Image.open(path) as image:
                    pixels = np.asarray(image.crop(box), dtype=np.float64)
                luma.append(pixels[...,0]*.2126 + pixels[...,1]*.7152 + pixels[...,2]*.0722)
            samples = np.stack(luma)
            result = measure(samples, expected)
            if supported and edge.any():
                ref_mean = expected[mask].mean()
                ref_contrast = np.quantile(reference_gradient[edge], .99)
                result.update(supported_samples=int(mask.sum()), supported_contours=int(edge.sum()),
                              supported_luma_error_percent=float(100*(samples[mask].mean()/ref_mean-1)),
                              supported_contrast_error_percent=float(100*(np.quantile(gradient(samples)[edge],.99)/ref_contrast-1)))
            values.append(result)
        report[clip] = dict(baseline=values[0],hierarchy=values[1])
    return report


def mirrored_floor(baseline, candidate, trace):
    from PIL import Image

    report = {}
    for clip in ('arrival', 'exhibit', 'exit'):
        stems = [f'{clip}-{1000 + frame}-' for frame in range(40)]
        support = []
        colors = {mode: [] for mode in ('probe', 'reference', 'baseline', 'hierarchy')}
        for stem in stems:
            with Image.open(baseline/(stem+'floor.pgm')) as image:
                floor = np.asarray(image) > 0
            coverage = phase0.raw(trace, stem+'trace1', 960, 540)['color'][::-1, :, 3]
            support.append(floor & (coverage >= .01))
            for mode in ('probe', 'reference'):
                colors[mode].append(phase0.capture(baseline, stem+mode))
            colors['baseline'].append(phase0.capture(baseline, stem+'ssr'))
            colors['hierarchy'].append(phase0.capture(candidate, stem+'ssr'))

        mask = np.stack(support)
        probe, reference = np.stack(colors['probe']), np.stack(colors['reference'])
        reference_gradient = phase0.gradient(reference-probe)
        floor_stencil = (mask[:, 1:-1, 1:-1] & mask[:, :-2, 1:-1] & mask[:, 2:, 1:-1] &
                         mask[:, 1:-1, :-2] & mask[:, 1:-1, 2:])
        contour = floor_stencil & (reference_gradient >= 1.0)
        shared = mask[1:] & mask[:-1]
        contour_pairs = shared[:, 1:-1, 1:-1] & (contour[1:] | contour[:-1])
        if not contour_pairs.any():
            raise ValueError(f'{clip}: insufficient supported floor contours')

        reference_luma = reference[mask].mean()
        reference_contrast = reference_gradient[contour].mean()
        results = {'supported_samples': int(mask.sum()), 'contour_samples': int(contour.sum())}
        for mode in ('baseline', 'hierarchy'):
            image = np.stack(colors[mode])
            residual_delta = np.diff(image-reference, axis=0)[:, 1:-1, 1:-1]
            contrast = phase0.gradient(image-probe)[contour].mean()
            results[mode] = dict(mean_luma_error_percent=float(100*(image[mask].mean()/reference_luma-1)),
                                 contrast_error_percent=float(100*(contrast/reference_contrast-1)),
                                 contour_residual_delta=phase0.rms(residual_delta[contour_pairs]))
        report[clip] = results
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=('thin','anchors','motion','sweep','mirrored-floor'))
    parser.add_argument('baseline', type=Path)
    parser.add_argument('candidate', nargs='?', type=Path)
    parser.add_argument('reference', nargs='?', type=Path)
    parser.add_argument('--supported', type=Path, help='Matched Phase 0 coverage readbacks for the supported-region checks.')
    args = parser.parse_args()
    if args.mode == 'thin':
        result = thin(args.baseline,args.candidate)
    elif args.mode == 'anchors':
        result = anchor_summary(args.baseline)
    elif args.mode == 'mirrored-floor':
        if args.supported is None:
            parser.error('mirrored-floor requires --supported with the fixed-step trace directory')
        result = mirrored_floor(args.baseline, args.candidate, args.supported)
    else:
        result = motion(args.baseline,args.candidate,args.reference,args.mode=='sweep',args.supported)
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
