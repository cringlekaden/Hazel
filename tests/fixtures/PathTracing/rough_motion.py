"""T3 linear reconstruction diagnostics. Display conversion only for the witness."""
import sys
from pathlib import Path
import numpy as np
from reconstruction import read, display, picture, sheet

root = Path(sys.argv[1])
names = ('VolumeGlass', 'FrostedSheets')
roi = np.s_[60:196, 40:216]
frames = []
history = {name: [] for name in names}
for i in range(24):
    panels = []
    for name in names:
        stem = f'{name}-{i}'
        target = read(root/'reference'/f'{stem}-reference.pfm')
        fx = read(root/'fx'/f'{stem}-fx.pfm')
        noisy = read(root/'fx'/f'{stem}-noisy.pfm')
        history[name].append(fx[roi])
        err = (fx-target)[roi]
        print(name, i, 'input', abs(noisy-target)[roi].mean(), 'output', abs(err).mean(),
              'p95', np.percentile(abs(err), 95))
        if i == 7:
            print(name, 'static mean temporal sigma', np.std(history[name][3:], axis=0).mean())
        if i in (8, 20):
            prev = read(root/'reference'/f'{name}-{i-1}-reference.pfm')
            delta = (prev-target)[roi]
            changed = np.max(abs(delta), axis=2) > .15
            # Projection of residual onto the previous image's contrast.
            lag = np.sum(err[changed]*delta[changed])/np.sum(delta[changed]**2)
            print(name, i, 'lag fraction', lag)
            if i == 8:
                old = read(root/'fx'/f'{name}-0-depth.pfm')[roi][:, :, 0]
                depth = read(root/'fx'/f'{stem}-depth.pfm')[roi][:, :, 0]
                reveal = depth > old+.0003
                print(name, 'reveal MAE', abs(err[reveal]).mean() if reveal.any() else 'no reveal', 'count', reveal.sum())
        panels.append([(label, picture(display(image))) for label, image in
                       [('Reference', target), ('4 spp', noisy), ('MetalFX', fx)]])
    frame = sheet(panels, f'Volume glass and frosted sheets    /    {i+1} of 24')
    if i in (7, 8, 19, 20):
        frame.save(root/f'compare-{i}.png')
    frames.append(frame)
frames[0].save(root/'motion.webp', save_all=True, append_images=frames[1:], duration=83,
               loop=0, lossless=True)
panels = []
for name in names:
    row = []
    for side in ('front', 'back'):
        ref, fx = [read(root/'detail'/f'{name}-{side}-{kind}.pfm') for kind in ('reference', 'fx')]
        # Reference-aligned horizontal contrast. Residual noise in the
        # 256 spp target also depresses the slope on very weak edges.
        g, f = (np.diff(a[roi], axis=1) for a in (ref, fx))
        print(name, side, 'MAE', abs(ref-fx)[roi].mean(), 'contrast slope', (f*g).sum()/(g*g).sum())
        row += [(side+' / '+label, picture(display(img))) for label, img in [('256 spp', ref), ('MetalFX', fx)]]
    panels.append(row)
sheet(panels, 'Emitter isolation   /   front cards and transmitted bars').save(root/'detail.png')
