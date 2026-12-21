"""Compare matched M4 captures before the display curve. Retain one motion witness."""
from pathlib import Path
import sys
import numpy as np
from PIL import Image
from reconstruction import read, display, picture, sheet


def compare(root):
    frames = []
    for i in range(24):
        panels = []
        for name in ('SmoothGlass', 'ThinSheets'):
            prefix = f'{name}-{i}'
            target = read(root/'reference'/f'{prefix}-reference.pfm')
            fx = read(root/'fx'/f'{prefix}-fx.pfm')
            raw = read(root/'fx'/f'{prefix}-noisy.pfm')
            roi = np.s_[60:196, 40:216]
            err = np.abs(fx-target)
            print(name, i, 'raw_MAE', np.abs(raw-target)[roi].mean(),
                  'fx_MAE', err[roi].mean(), 'fx_p95', np.percentile(err[roi], 95))
            panels.append([('Reference', picture(display(target))),
                           ('MetalFX input', picture(display(raw))),
                           ('MetalFX output', picture(display(fx)))])
        frame = sheet(panels, f'Smooth glass and thin sheets    /    frame {i+1} of 24')
        if i in (7, 19, 20):
            frame.save(root/f'compare-{i}.png')
        frames.append(frame)
    frames[0].save(root/'motion.webp', save_all=True, append_images=frames[1:],
                   duration=83, loop=0, lossless=True)


if __name__ == '__main__':
    compare(Path(sys.argv[1]))
