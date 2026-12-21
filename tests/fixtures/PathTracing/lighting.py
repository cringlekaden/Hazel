"""Generate a bounded Day measurement plan or check paired source attribution."""
import argparse
from pathlib import Path

import numpy as np

from reconstruction import read


SEEDS = (811, 3407, 197, 7201)
VIEWS = (3, 5, 7)
MASKS = (31, 1, 2, 4, 8, 16)


def plan():
    for view in VIEWS:
        for i, seed in enumerate(SEEDS):
            for law in ('abc' if i % 2 == 0 else 'cba'):
                print(f'{law}{view}-{seed}-d8', view, 128, 8, seed, 256, 31, 0)
            for mask in MASKS:
                print(f'c{view}-{seed}-{mask}', view, 128, 8, seed, 128, mask, 0)


def check(folder, log):
    work = {}
    for line in log.read_text().splitlines():
        if line.startswith('STUDY '):
            _, name, *values = line.split()
            row = dict(pair.split('=') for pair in values)
            work[name, int(row['n'])] = row['closest'], row['visibility']
    for view in VIEWS:
        estimates = []
        for seed in SEEDS:
            names = [f'c{view}-{seed}-{mask}' for mask in MASKS]
            if len({work[name, 128] for name in names}) != 1:
                raise ValueError(f'Masking changed path work at marker {view}, seed {seed}')
            rgb = np.array([read(folder / f'{name}-128.pfm') for name in names], dtype=np.float64)
            residual = np.abs(rgb[0] - rgb[1:].sum(axis=0)).sum()
            if not residual < rgb[0].sum() * 1e-5:
                raise ValueError(f'Unreconciled RGB at marker {view}, seed {seed}')
            estimates.append(rgb.mean(axis=(1, 2)) @ [.2126, .7152, .0722])
        values = np.array(estimates)
        print(view, 'total, directional, point, spot, area, sky')
        print('mean', values.mean(axis=0))
        print('seed SE', values.std(axis=0, ddof=1) / np.sqrt(len(SEEDS)))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', nargs=2, type=Path, metavar=('PFM_FOLDER', 'LOG'))
    args = parser.parse_args()
    if args.check:
        check(*args.check)
    else:
        plan()
