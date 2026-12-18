#!/usr/bin/env python3
"""Validate one prior fixed-step SSR sample per planar receiver pixel."""
import argparse
from collections import defaultdict
import csv
import json
from pathlib import Path
import subprocess

import numpy as np

PIXEL = np.dtype([('hit', '<f4', 4), ('radiance', '<f2', 4), ('normal', '<f2', 2),
                  ('depth', '<f4'), ('roughness', '<f4'), ('id', '<i4'), ('source', '<i4'), ('reason', '<i4')])
COVERAGE = .01


def matrix(row, prefix):
    return np.array([float(row[f'{prefix}{c}{r}']) for c in range(4) for r in range(4)]).reshape(4, 4).T


def unproject(pixel, depth, inverse, extent):
    clip = np.column_stack((pixel*2/extent-1, depth*2-1, np.ones(len(pixel))))
    point = clip @ inverse.T
    return point[:, :3]/point[:, 3, None]


def project(point, vp, extent):
    clip = point @ vp[:, :3].T + vp[:, 3]
    with np.errstate(divide='ignore', invalid='ignore'):
        ndc = clip[:, :3]/clip[:, 3, None]
    pixel = (ndc[:, :2]*.5+.5)*extent
    depth = ndc[:, 2]*.5+.5
    valid = (clip[:, 3]>0) & (depth>=0) & (depth<1) & (pixel>=0).all(axis=1) & (pixel<extent).all(axis=1)
    return pixel, valid


def point_sample(image, pixel):
    extent = np.array(image.shape[::-1])
    x, y = np.clip(np.nan_to_num(pixel, nan=-1), 0, extent-1).astype(int).T
    return image[y,x], np.column_stack((x, y))


def decode_normal(encoded):
    xy = encoded.astype(np.float64)
    z = 1-np.abs(xy).sum(axis=1)
    xy += np.where(xy>=0, -1, 1)*np.maximum(-z, 0)[:, None]
    normal = np.column_stack((xy, z))
    return normal/np.linalg.norm(normal, axis=1)[:, None]


def normal_matches(normal, previous):
    return (normal*decode_normal(previous)).sum(axis=1)>=.98


def inside_receiver(point, row):
    minimum = np.array([float(row['min_x']), float(row['min_z'])])
    maximum = np.array([float(row['max_x']), float(row['max_z'])])
    return ((np.abs(point[:,1]-float(row['height']))<.006) &
            (point[:, (0,2)]>=minimum).all(axis=1) & (point[:, (0,2)]<=maximum).all(axis=1))


def transform(current, previous, identity):
    entry = current.get(identity)
    old = previous.get(identity)
    if entry is None or old is None or entry[0] != old[0]:
        return None
    try:
        delta = old[1] @ np.linalg.inv(entry[1])
    except np.linalg.LinAlgError:
        return None
    # Deformation, handedness changes and extreme scale are unsupported.
    linear = delta[:3,:3]
    if not np.isfinite(delta).all() or np.linalg.det(linear)<=0 or not np.allclose(linear.T@linear, np.eye(3), atol=.005):
        return None
    return delta


def move(point, transform_matrix):
    return point @ transform_matrix[:3,:3].T + transform_matrix[:3,3]


def trace_file(folder, stem, extent):
    path = folder/(stem+'.trace')
    if path.exists():
        data = np.fromfile(path, PIXEL)
    else:
        data = np.frombuffer(subprocess.check_output(['zstd','-dc',str(path)+'.zst']), PIXEL)
    return data.reshape(extent[1], extent[0])


def history(current, previous, current_geometry, previous_geometry, row, old_row, extent):
    height, width = current.shape
    samples = {mode: np.zeros((height,width,4), dtype='<f2') for mode in ('receiver','hit')}
    counts = dict(receiver_pixels=0, eligible=0, source_visible=0, receiver=0, hit=0, epoch_reset=0)
    floor = int(row['floor'])
    y,x = np.nonzero(current['id']==floor)
    vp = matrix(row, 'vp')
    inverse = np.linalg.inv(vp)
    floor_point = unproject(np.column_stack((x+.5,y+.5)), current['depth'][y,x], inverse, extent)
    reflected = current[y,x]
    member = inside_receiver(floor_point, row)
    counts['receiver_pixels'] = int(member.sum())
    eligible = (member & (reflected['reason']==9) & (reflected['hit'][:,3]>=COVERAGE) & (reflected['source']>=0) &
                np.isfinite(reflected['radiance'][:,:3]).all(axis=1) & (reflected['radiance'][:,:3]>=0).all(axis=1))
    counts['eligible'] = int(eligible.sum())
    if not eligible.any():
        return samples, counts
    if old_row is None or row['cut']=='1' or row['epoch']!=old_row['epoch'] or row['camera']!=old_row['camera']:
        counts['epoch_reset'] = counts['eligible']
        return samples, counts

    floor_delta = transform(current_geometry, previous_geometry, floor)
    if floor_delta is None or old_row['floor']!=row['floor']:
        return samples, counts
    x, y, floor_point, reflected = x[eligible],y[eligible],floor_point[eligible],reflected[eligible]
    old_vp = matrix(old_row, 'vp')
    old_inverse = np.linalg.inv(old_vp)
    old_receiver, old_receiver_valid = project(move(floor_point, floor_delta), old_vp, extent)
    receiver_normal = decode_normal(reflected['normal']) @ floor_delta[:3,:3].T
    hit, source = reflected['hit'], reflected['source']
    source_record, source_sample = point_sample(current, hit[:,:2])
    source_matches = (source_record['id']==source) & (source_record['depth']==hit[:,2])
    source_world = unproject(source_sample+.5, hit[:,2], inverse, extent)
    source_normal = decode_normal(source_record['normal'])
    prior_source_world = np.zeros_like(source_world)
    prior_source_normal = np.zeros_like(source_normal)
    moved = np.zeros(len(source), dtype=bool)
    for identity in np.unique(source):
        delta = transform(current_geometry, previous_geometry, int(identity))
        if delta is not None:
            mask = source==identity
            prior_source_world[mask] = move(source_world[mask], delta)
            prior_source_normal[mask] = source_normal[mask] @ delta[:3,:3].T
            moved[mask] = True

    old_source, old_source_onscreen = project(prior_source_world, old_vp, extent)
    visible, _ = point_sample(previous, old_source)
    # Compare in world units so far-depth quantization cannot admit a new occluder.
    prior_visible_point = unproject(old_source, visible['depth'], old_inverse, extent)
    visible_source = (moved & source_matches & old_source_onscreen & (visible['id']==source) &
                      (np.linalg.norm(prior_visible_point-prior_source_world, axis=1)<.035) &
                      normal_matches(prior_source_normal, visible['normal']) &
                      (np.abs(source_record['roughness']-visible['roughness'])<=.03))
    counts['source_visible'] = int(visible_source.sum())
    if not visible_source.any():
        return samples, counts

    virtual_source = prior_source_world.copy()
    virtual_source[:,1] = 2*float(old_row['height'])-virtual_source[:,1]
    hit_receiver, hit_valid = project(virtual_source, old_vp, extent)
    for mode, old_pixel, onscreen in (('receiver',old_receiver,old_receiver_valid), ('hit',hit_receiver,hit_valid)):
        prior, prior_pixel = point_sample(previous, old_pixel)
        prior_world = unproject(prior_pixel+.5, prior['depth'], old_inverse, extent)
        sample = prior['radiance'][:,:3]
        position_matches = np.linalg.norm(prior['hit'][:,:2]-old_source, axis=1)<=1.6
        # Reconstruct the recorded previous hit as an independent check on the
        # projected main-view lookup. A matching entity alone may span a room.
        prior_hit_world = unproject(np.floor(prior['hit'][:,:2])+.5, prior['hit'][:,2], old_inverse, extent)
        accepted = (visible_source & onscreen & (prior['id']==floor) & inside_receiver(prior_world,old_row) &
                    normal_matches(receiver_normal, prior['normal']) &
                    (np.abs(prior['roughness']-reflected['roughness'])<=.03) &
                    (prior['reason']==9) & (prior['hit'][:,3]>=COVERAGE) & (prior['source']==source) & position_matches &
                    (np.linalg.norm(prior_hit_world-prior_source_world,axis=1)<.09) &
                    np.isfinite(sample).all(axis=1) & (sample>=0).all(axis=1))
        samples[mode][y[accepted],x[accepted],:3] = sample[accepted]
        samples[mode][y[accepted],x[accepted],3] = .5
        counts[mode] = int(accepted.sum())
    return samples, counts


def replay(capture, output, extent):
    geometry = defaultdict(dict)
    with (capture/'geometry.csv').open() as stream:
        for row in csv.DictReader(stream):
            key = row['clip'], int(row['frame'])
            identifier = int(row['id'])
            entry = (row['identity'], row['mesh'], row['materials']), matrix(row, 'world')
            if identifier in geometry[key]:
                # A picking ID that cannot identify a single geometry transform
                # must not admit stale history.
                geometry[key][identifier] = None
            else:
                geometry[key][identifier] = entry
    with (capture/'study.csv').open() as stream:
        frames = list(csv.DictReader(stream))
    output.mkdir(parents=True,exist_ok=True)
    previous = old_row = None
    previous_geometry = {}
    totals = defaultdict(lambda: defaultdict(int))
    with (output/'reuse.csv').open('w') as stream:
        writer = None
        for row in frames:
            clip, index = row['clip'], int(row['frame'])
            if old_row is not None and (old_row['clip']!=clip or int(old_row['frame'])+1!=index):
                previous = old_row = None
            stem = f'{clip}-{1000+index}'
            current = trace_file(capture, stem, extent)
            current_geometry = geometry[clip,index]
            maps, counts = history(current, previous, current_geometry, previous_geometry, row, old_row, extent)
            for mode, values in maps.items():
                values.tofile(output/(stem+'-'+mode+'.half'))
            report_row = {'clip': clip, 'frame': index, **counts}
            if writer is None:
                writer = csv.DictWriter(stream, fieldnames=report_row.keys())
                writer.writeheader()
            writer.writerow(report_row)
            if index>=0:
                for key, count in counts.items():
                    totals[clip][key] += count
            previous, previous_geometry, old_row = current, current_geometry, row
    for stats in totals.values():
        for mode in ('receiver','hit'):
            stats[mode+'_fraction'] = stats[mode]/max(stats['eligible'],1)
    (output/'reuse.json').write_text(json.dumps(totals,indent=2)+'\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--width', type=int, default=960)
    parser.add_argument('--height', type=int, default=540)
    args = parser.parse_args()
    replay(args.capture, args.output, np.array([args.width,args.height]))


if __name__ == '__main__':
    main()
