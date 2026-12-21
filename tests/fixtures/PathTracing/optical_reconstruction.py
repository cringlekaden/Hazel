"""Score the P2 replay against disjoint raw seeds, without filtering highlights."""
import argparse
import csv
from pathlib import Path
import sys

import numpy as np
from reconstruction import display, read


def luminance(rgb):
    return rgb @ np.array([.2126, .7152, .0722])


def rms(a):
    return np.sqrt(np.mean(a * a))


def references(folder, day, scene, frame):
    if scene.startswith('day') and frame == 7:
        if day is None:
            raise ValueError('Supply the P1c Sequence 2 Day reference directory with --day')
        paths = [day / f'c{scene[3:]}-{seed}-2048.pfm' for seed in (59123, 71363, 81371, 91721)]
    else:
        spp = 256 if frame == 7 else 64
        paths = [folder / f'{scene}-{frame}-ref{seed}-{spp}.pfm' for seed in (47111, 62017)]
    return np.stack([read(path).astype(np.float64) for path in paths])


def score(folder, reference, day, scene):
    def plane(i, name):
        return read(folder / f'{scene}-{i}-{name}.pfm').astype(np.float64)

    # Hold screen-space exposure fixed. The lag projection measures residual
    # similarity to a prior pose, not physical delay or elapsed frames.
    history = None
    for frame in (7, 12, 19, 20):
        seeds = references(reference, day, scene, frame)
        truth = np.mean(seeds, axis=0)
        image = plane(frame, 'fx')
        y = luminance(truth)
        fy = luminance(image)
        sy = luminance(seeds)
        target = luminance(display(truth))
        error = luminance(display(image)) - target
        gradient = np.hypot(*np.gradient(target))
        edges = gradient >= np.quantile(gradient, .90)
        depth = plane(frame, 'depth')[..., 0]
        lag = revealed = flicker = ''
        if history is None:
            frames = [luminance(display(plane(i, 'fx'))) for i in range(4, 8)]
            flicker = np.std(frames, axis=0).mean()
        else:
            prior, z = history
            delta = prior - target
            if np.any(delta):
                lag = np.sum(delta * error) / np.sum(delta * delta)
            # Screen-space retreat is a proxy. Do not mix a cut into this metric.
            retreat = depth - z
            mask = retreat > max(1e-5, np.quantile(retreat, .95))
            if frame != 20 and mask.any():
                revealed = rms(error[mask])
        history = target, depth
        yield [scene, frame, y.mean(), sy.mean((1, 2)).std(ddof=1) / np.sqrt(len(seeds)),
               rms(sy.std(axis=0, ddof=1)) / np.sqrt(len(seeds)), fy.mean(),
               np.quantile(y, .999), np.quantile(fy, .999),
               rms(luminance(plane(frame, 'noisy')) - y), rms(fy - y),
               rms(error), rms(error[edges]), flicker, lag, revealed]


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('reference', type=Path)
    parser.add_argument('guided', type=Path)
    parser.add_argument('--day', type=Path)
    args = parser.parse_args()
    scenes = ['SmoothGlass', 'Mirror', 'VolumeGlass', 'HollowGlass', 'RingGlass',
              'MaterialGallery', 'Cornell', 'studio']
    if (args.guided / 'lamp-7-fx.pfm').exists():
        scenes.append('lamp')
    if args.day or any(args.guided.glob('day*-fx.pfm')):
        scenes.extend(['day3', 'day5', 'day7'])
    out = csv.writer(sys.stdout, lineterminator='\n')
    out.writerow('scene frame refY refMeanSE refPixelSE fxY ref999 fx999 noisyRMSE fxRMSE displayRMSE '
                 'edgeRMSE stationarySD lagProjection retreatRMSE'.split())
    for scene in scenes:
        out.writerows(score(args.guided, args.reference, args.day, scene))
