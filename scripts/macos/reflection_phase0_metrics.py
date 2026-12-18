#!/usr/bin/env python3
"""Measure Phase 0 geometry, radiance, and motion from matched native readbacks."""
import argparse
import csv
import json
import re
from pathlib import Path

import numpy as np
from PIL import Image

HIT_FORMAT = np.dtype([('color', '<f4', (4,)), ('id', '<i4'), ('depth', '<f4')])
LUMA = [.2126, .7152, .0722]


def rows(folder):
    with (folder/'frames.csv').open() as source:
        return list(csv.DictReader(source))


def matrix(row):
    return np.array([float(row[f'vp{c}{r}']) for c in range(4) for r in range(4)]).reshape(4, 4).T


def raw(folder, stem, width, height):
    return np.fromfile(folder/(stem + '.bin'), HIT_FORMAT).reshape(height, width)


def capture(folder, stem):
    with Image.open(folder/(stem + '.ppm')) as source:
        pixels = np.asarray(source, dtype=np.float32)
        return pixels[...,0]*LUMA[0] + pixels[...,1]*LUMA[1] + pixels[...,2]*LUMA[2]


def geometry(folder):
    report = {}
    width, height = 320, 180
    floor_id, source_id, _, _, far_id = map(int, (folder/'fixture-ids.txt').read_text().split())
    y, x = np.indices((height, width))
    xy = np.stack(((x+.5)*2/width-1, (y+.5)*2/height-1), axis=-1)
    for projection in ('perspective', 'ortho'):
        vp = matrix(next(r for r in rows(folder) if r['clip'] == projection))
        inv = np.linalg.inv(vp)
        stem = projection + '-1000-'
        images = {mode: raw(folder, stem+mode, width, height) for mode in
                  ('probe', 'ssr', 'planar', 'reference', 'trace1', 'trace2', 'trace3', 'short-budget')}

        def unproject(z):
            q = np.concatenate((xy, np.full((*x.shape, 1), z), np.ones((*x.shape, 1))), axis=-1) @ inv.T
            return q[..., :3]/q[..., 3:]

        direction = unproject(1) - unproject(-1)
        near = unproject(-1)
        with np.errstate(divide='ignore', invalid='ignore'):
            receiver = near - direction * (near[..., 1]/direction[..., 1])[..., None]
            reflected = direction * [1, -1, 1]
            wall_t = (-3 - receiver[..., 2])/reflected[..., 2]
            blocker_t = (-2.50 - receiver[..., 2])/reflected[..., 2]
            wall = receiver + wall_t[..., None]*reflected
            blocker = receiver + blocker_t[..., None]*reflected
            far_t = (-8 - receiver[..., 2])/reflected[..., 2]
            far = receiver + far_t[..., None]*reflected
        mirror = (images['probe']['id'] == floor_id) & (wall_t > 0) & (reflected[..., 2] < 0)
        wall_core = mirror & (np.abs(wall[..., 0]) < 1.35) & (wall[..., 1] > .14) & (wall[..., 1] < 2.24)
        before = (blocker_t > 0) & (blocker_t < wall_t)
        blocked = before & (np.abs(blocker[..., 0]-.08) < .21) & (blocker[..., 1] > .68) & (blocker[..., 1] < 1.52)
        near_blocker = before & (np.abs(blocker[..., 0]-.08) < .40) & (blocker[..., 1] > .50) & (blocker[..., 1] < 1.70)
        supported = wall_core & ~near_blocker
        far_height = 3.4 if projection == 'ortho' else 6.4
        far_core = (images['probe']['id'] == floor_id) & (far_t > 0) & (reflected[..., 2] < 0)
        offscreen = far_core & (np.abs(far[..., 0]-2.4) < .31) & (np.abs(far[..., 1]-far_height) < .31)
        near_far = far_core & (np.abs(far[..., 0]-2.4) < .50) & (np.abs(far[..., 1]-far_height) < .50)
        guarded_miss = mirror & ((np.abs(wall[..., 0]) > 1.64) | (wall[..., 1] > 2.56)) & ~near_far
        with np.errstate(invalid='ignore'):
            homogeneous = np.concatenate((wall, np.ones((*x.shape, 1))), axis=-1) @ vp.T
            with np.errstate(divide='ignore'):
                wall_ndc = homogeneous[..., :3]/homogeneous[..., 3:]
        with np.errstate(invalid='ignore'):
            q = np.concatenate((far, np.ones((*x.shape, 1))), axis=-1) @ vp.T
        with np.errstate(divide='ignore', invalid='ignore'):
            ndc = q[..., :3]/q[..., 3:]
        offscreen &= (q[..., 3] <= 0) | (np.abs(ndc[..., :2]) >= 1).any(axis=-1)
        main_uv = (np.clip(wall_ndc[..., :2], -1, .99999)*.5+.5)*[width,height]
        sx, sy = np.nan_to_num(main_uv).astype(int).transpose(2,0,1)
        occluded = supported & (np.abs(wall_ndc[..., :2]) < .99).all(axis=-1) & (
            images['probe']['id'][sy,sx] != source_id) & (
            images['probe']['depth'][sy,sx] < wall_ndc[...,2]*.5+.5-1e-5)
        active = {mode: (images[mode]['color'][..., 0] - images['probe']['color'][..., 0]) > .011
                  for mode in ('planar', 'reference', 'ssr')}

        trace = images['trace1']['color']
        status = images['trace2']['color']
        hit = status[..., 2] == 9
        hy, hx = trace[..., 1][hit].astype(int), trace[..., 0][hit].astype(int)
        packed = status[hit, :2].astype(np.uint32)
        src = (packed[:, 0] | (packed[:, 1] << 16)).view(np.int32)
        exact_ids = np.array_equal(src, images['probe']['id'][hy, hx])
        source_map = np.full(hit.shape, -1, dtype=np.int32)
        source_map[hit] = src
        wall_visible = supported & (np.abs(wall_ndc[..., :2]) < .99).all(axis=-1) & (
            images['probe']['id'][sy,sx] == source_id)
        oracle_matches = wall_visible & hit & (source_map == source_id)
        expected_hit_pixels = (wall_ndc[..., :2]*.5+.5)*[width,height]
        geometric_error = np.linalg.norm(trace[oracle_matches, :2]-expected_hit_pixels[oracle_matches], axis=-1)
        source_depth_error = np.abs(trace[hit, 2] - images['probe']['depth'][hy, hx])
        receiver_depth_error = np.abs(images['trace3']['color'][..., 0] - images['probe']['depth'])
        bad = ~hit & ((trace[..., 0:2] != -1).any(axis=-1) | (trace[..., 2] != 1) | (trace[..., 3] != 0))
        known = {mode: {'supported': int((active[mode] & supported).sum()),
                        'offscreen': int((active[mode] & offscreen).sum()),
                        'camera_occluded': int((active[mode] & occluded).sum()),
                        'blocked_leaks': int((active[mode] & blocked & wall_core).sum()),
                        'guarded_miss_leaks': int((active[mode] & guarded_miss).sum())}
                 for mode in active}
        report[projection] = dict(supported=int(supported.sum()), offscreen=int(offscreen.sum()),
                                  camera_occluded=int(occluded.sum()), main_far_source_pixels=int((images['probe']['id']==far_id).sum()),
                                  blocked=int((blocked & wall_core).sum()), guarded_miss=int(guarded_miss.sum()),
                                  output=known, supported_trace=int(hit.sum()), exact_trace_ids=bool(exact_ids),
                                  correct_wall_trace=int(np.count_nonzero(src == source_id)),
                                  oracle_wall_visible=int(wall_visible.sum()),
                                  oracle_wall_first_id=int(oracle_matches.sum()),
                                  oracle_wall_missed=int((wall_visible & ~hit).sum()),
                                  oracle_wall_wrong_first_id=int((wall_visible & hit & (source_map != source_id)).sum()),
                                  oracle_hit_p95_pixels=float(np.quantile(geometric_error, .95)) if geometric_error.size else None,
                                  source_depth_max=float(source_depth_error.max(initial=0)),
                                  receiver_depth_max=float(receiver_depth_error.max(initial=0)),
                                  invalid_trace_contract=int(bad.sum()),
                                  exhausted_at_short_budget=int((images['short-budget']['color'][..., 2] == 5).sum()))
    return report


def rms(values):
    return float(np.sqrt(np.square(values).mean()))


def gradient(img):
    return np.hypot(img[:, 1:-1, 2:]-img[:, 1:-1, :-2], img[:, 2:, 1:-1]-img[:, :-2, 1:-1]) * .5


def motion(folder, masks=None):
    report = {}
    clips = sorted({row['clip'] for row in rows(folder)})
    for clip in clips:
        paths = sorted((masks or folder).glob(f'{clip}-*-floor.pgm'))
        if not paths:
            continue
        stems = [p.name[:-len('floor.pgm')] for p in paths]
        mask = np.stack([np.asarray(Image.open(p)) > 0 for p in paths])
        color = {mode: np.stack([capture(folder, s+mode) for s in stems]) for mode in
                 ('probe', 'ssr', 'planar', 'reference')}
        # Reference contrast is measured on its reflection contribution.
        reference = color['reference']-color['probe']
        edge = gradient(reference)
        floor = mask[:, 1:-1, 1:-1] & mask[:, :-2, 1:-1] & mask[:, 2:, 1:-1] & mask[:, 1:-1, :-2] & mask[:, 1:-1, 2:]
        contour = floor & (edge >= 1.0)
        stable = mask[1:] & mask[:-1]
        if not contour.any() or not stable.any():
            report[clip] = {'floor_samples': int(mask.sum()), 'contour_samples': int(contour.sum())}
            continue
        contour_pairs = stable[:, 1:-1, 1:-1] & (contour[1:] | contour[:-1])
        ref_contrast = float(edge[contour].mean())
        report[clip] = {mode: dict(
            residual_delta=rms(np.diff(img-color['reference'], axis=0)[stable]),
            contour_residual_delta=rms(np.diff(img-color['reference'], axis=0)[:, 1:-1, 1:-1][contour_pairs]),
            contour_contrast=float(gradient(img-color['probe'])[contour].mean()),
            contrast_relative_error=float(gradient(img-color['probe'])[contour].mean()/ref_contrast-1),
            mean_floor_luma=float(img[mask].mean()))
            for mode, img in color.items()}
        report[clip]['contour_samples'] = int(contour.sum())
    return report


def timing(folder):
    logs = (folder/'run.log').read_text()
    feedback = {int(k): (float(b)-float(a))*1000 for k,a,b in
                re.findall(r'M3_OFFSCREEN_FEEDBACK frame=(\d+) gpu_start=(\S+) gpu_end=(\S+)', logs)}
    report = {}
    for clip in sorted({row['clip'] for row in rows(folder)}):
        records = {}
        for row in rows(folder):
            if row['clip'] == clip and int(row['frame']) >= 0:
                value = float(row['gpu_gl_ns'])/1e6 or feedback[int(row['serial'])]
                records.setdefault(row['mode'], []).append((value, int(row['draws']), float(row['cpu_record_ms'])))
        baseline = np.array(records['probe'])
        report[clip] = {name: dict(gpu_median=float(np.median(a[:, 0])), delta_median=float(np.median(a[:, 0]-baseline[:, 0])),
                                   delta_p95=float(np.quantile(a[:, 0]-baseline[:, 0], .95, method='higher')),
                                   additional_draws=int(np.median(a[:, 1]-baseline[:, 1])),
                                   record_ms_delta=float(np.median(a[:, 2]-baseline[:, 2])))
                        for name, raw in records.items() if (a := np.array(raw)).size}
    report['metal_final'] = re.findall(r'METAL_FINAL (.+)', logs)
    return report


def trace(folder):
    points = np.array([[x,0,z,1] for x in np.arange(-4,5,.5) for z in np.arange(-4,6.1,.5)])
    floor = int((folder/'fixture-ids.txt').read_text())
    report = {}
    for clip in sorted({x['clip'] for x in rows(folder)}):
        samples, valid, reasons, ids = [], [], [], []
        for row in rows(folder):
            if row['clip'] != clip or row['mode'] != 'trace1':
                continue
            p = points @ matrix(row).T
            uv = p[:, :3]/p[:, 3:]*.5+.5
            inside = (p[:, 3] > 0) & (uv > 0).all(axis=1) & (uv < 1).all(axis=1)
            x,y = np.clip((uv[:, :2]*[960,540]).astype(int),[0,0],[959,539]).T
            stem = f"{clip}-{1000+int(row['frame'])}-"
            record = raw(folder,stem+'trace1',960,540)[y,x]
            status = raw(folder,stem+'trace2',960,540)['color'][y,x]
            support = inside & (record['id'] == floor) & (np.abs(record['depth']-uv[:,2]) < .0002)
            valid.append(support)
            samples.append(record['color'][:, 3])
            reasons.extend(status[support, 2].astype(int).tolist())
            source = status[:, :2].astype(np.uint32)
            ids.append((source[:, 0] | (source[:, 1] << 16)).view(np.int32))
        values, valid, ids = np.array(samples), np.array(valid), np.array(ids)
        visible = values >= .01
        shared = valid[1:] & valid[:-1]
        active = shared & (visible[1:] | visible[:-1])
        report[clip] = dict(active_pairs=int(active.sum()), coverage_flips=int(((visible[1:] != visible[:-1]) & active).sum()),
                            confident_identity_changes=int(((ids[1:] != ids[:-1]) & shared & visible[1:] & visible[:-1]).sum()),
                            confidence_delta_p95=float(np.quantile(np.abs(np.diff(values, axis=0))[active], .95)) if active.any() else None,
                            reasons=np.bincount(reasons, minlength=10).tolist())
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=('geometry', 'motion', 'timing', 'trace'))
    parser.add_argument('folder', type=Path)
    parser.add_argument('--masks', type=Path, help='Matched spatial receiver masks for the Metal TAA capture.')
    args = parser.parse_args()
    run = {'geometry': geometry, 'motion': motion, 'timing': timing, 'trace': trace}
    report = motion(args.folder, args.masks) if args.mode == 'motion' else run[args.mode](args.folder)
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
