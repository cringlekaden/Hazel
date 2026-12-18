"""Compare the two moving alpha edges with their analytic pixel integrals."""
from pathlib import Path
import sys
import numpy as np
from reconstruction import display, picture, read, sheet


def edges(folder):
    rows = []
    x = np.arange(128)
    for i in range(24):
        def plane(name):
            return read(folder/f'edge-{i}-{name}.pfm')

        shift = 0 if i < 8 else .003*(i-7) if i < 20 else -.025
        scale = 64/np.tan(.225)
        front = 64+scale*shift/.5
        rear = 64+scale*shift/1.5
        # A camera sample in the overlap sees green only through a hole.
        overlap = np.maximum(0, np.minimum(x+1, rear)-np.maximum(x, front))
        target = np.zeros((128, 3))
        target[:, 0] = .6*np.clip(x+1-front, 0, 1)
        target[:, 1] = np.clip(rear-x, 0, 1)-.6*overlap
        fx = plane('fx')
        band = fx[48:80]
        assert abs(band[:, 100:120, 0].mean()-.6) < .04
        assert abs(band[:, 8:30, 1].mean()-1) < .04
        if i in (0, 8, 20):
            motion = plane('motion')[64, 110, 0]
            expected = -scale*.003/.5 if i == 8 else 0
            assert abs(motion-expected) < .01, (i, motion, expected)
        # Quantify leakage into the first fully uncovered front pixel.
        leakage = band[:, int(front)-1, 0].mean()
        error = np.abs(band-target)
        mask = (abs(x+.5-front)<2) | (abs(x+.5-rear)<2)
        print(f'{i:2d} edge_MAE={error[:,mask,:2].mean():.5f} '
              f'interior_MAE={error[:,~mask,:2].mean():.5f} red_leak={leakage:.5f}')
        if i in (0, 7, 12, 19, 20, 23):
            rows.append([(label, picture(display(data))) for label, data in (
                (f'Frame {i+1} raw', plane('noisy')), ('MetalFX', fx),
                ('Analytic band', np.repeat(target[None, :, :], 128, axis=0)))])
    sheet(rows, 'Fractional front / masked rear   4 spp').save(folder/'edge.png')


if __name__ == '__main__':
    edges(Path(sys.argv[1]))
