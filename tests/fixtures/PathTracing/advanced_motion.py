"""Material gallery. Compare raw scene-linear independent targets with 4 spp MetalFX."""
from pathlib import Path
import sys
import numpy as np
from reconstruction import read, display, picture, sheet

root = Path(sys.argv[1])
ring = (root/'reference/RingGlass-7-reference.pfm').exists()
hollow = (root/'reference/HollowGlass-7-reference.pfm').exists()
prefix = 'RingGlass-' if ring else 'HollowGlass-' if hollow else 'MaterialGallery-'
frames = []
regions = [('brush',70,68), ('coat',186,68), ('sheen',70,182), ('film',186,182)]
if hollow or ring:
    regions = [('vase',72,130), ('ring' if ring else 'cup',190,130)]
history = {name: [] for name, _, _ in regions}
yy, xx = np.mgrid[:256,:256]
for i in range(24):
    tag = prefix+str(i)
    target = read(root/'reference'/(tag+'-reference.pfm'))
    fx = read(root/'fx'/(tag+'-fx.pfm'))
    noisy = read(root/'fx'/(tag+'-noisy.pfm'))
    for name, x, y in regions:
        # Inner disc avoids shelf and silhouette contamination. Use the
        # perspective projection of the translated sphere center.
        offset = 0 if i<8 else .018*(i-7) if i<20 else -.15
        roi = (xx-x-offset*128/np.tan(np.pi/8)/3.55)**2+(yy-y)**2 < 40**2
        if i < 8:
            history[name].append(fx[roi])
        if i==7:
            print(name, 'static sigma', np.std(history[name][3:], axis=0).mean())
        if i in (0,8,20):
            for layer in ('motion','normal','specular','roughness','distance'):
                g = read(root/'fx'/f'{tag}-{layer}.pfm')[roi]
                print(name, i, layer, np.median(g, axis=0), g.min(), g.max())
        if i in (7,8,19,20):
            err = fx[roi]-target[roi]
            yref = target[roi].mean(axis=1)
            bright = yref>=np.percentile(yref,95)
            ratio = fx[roi][bright].mean()/target[roi][bright].mean()
            delta = (previous-target)[roi]
            lag = np.sum(err*delta)/np.sum(delta**2)
            print('ROI',name,i,'MAE',np.abs(err).mean(),'highlights',ratio,'lag',lag)
    previous = target
    panels = [(label, picture(display(data))) for label,data in
              [('Reference',target),('4 spp', noisy),('MetalFX',fx)]]
    title = 'Hollow glass    /    smooth and rough' if hollow else 'Brushed metal, clearcoat, velvet and film'
    if ring:
        title = "Bulk iridescence    /    coated ring and absorbing vase"
    frame = sheet([panels],f'{title}    /    {i+1} of 24')
    if i in (7,8,19,20):
        frame.save(root/f'compare-{i}.png')
    frames.append(frame)
frames[0].save(root/'motion.webp', save_all=True, append_images=frames[1:], duration=83,
               loop=0, lossless=True)
