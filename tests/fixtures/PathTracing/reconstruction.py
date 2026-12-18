"""Analyze explicit MetalFX fixture exports. Run with the evidence directory as argument."""
from pathlib import Path
import csv
import sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont


def read(path):
    with path.open('rb') as f:
        assert f.readline().strip() == b'PF'
        w, h = map(int, f.readline().split())
        assert float(f.readline()) == -1
        data = np.fromfile(f, '<f4').reshape(h, w, 3)[::-1]
    assert np.isfinite(data).all(), path
    return data


def display(rgb):
    """Hazel neutral curve and sRGB, manual 0 EV, before quantization."""
    rgb = rgb.clip(0)
    floor = rgb.min(axis=-1, keepdims=True)
    val = rgb - np.where(floor < .08, floor-6.25*floor*floor, .04)
    top = val.max(axis=-1, keepdims=True)
    c = 1-.0576/np.maximum(top-.52, .24)
    sat = 1/(1+.15*(top-c))
    val = np.where(top >= .76, c*(1-sat*(1-val/np.maximum(top, .76))), val).clip(0, 1)
    return np.where(val < .0031308, 12.92*val, 1.055*val**(1/2.4)-.055)


def picture(encoded):
    return Image.fromarray(np.rint(255*encoded.clip(0, 1)).astype('uint8'))


def sheet(rows, title):
    w, h = rows[0][0][1].size
    result = Image.new('RGB', (16+len(rows[0])*(w+16), 50+len(rows)*(h+44)), '#14191c')
    draw = ImageDraw.Draw(result)
    font = ImageFont.truetype('/System/Library/Fonts/Supplemental/Arial.ttf', 16)
    draw.text((16, 14), title, font=font, fill='#68e3b0')
    for j, row in enumerate(rows):
        for i, (label, image) in enumerate(row):
            x, y = 16+i*(w+16), 44+j*(h+44)
            draw.text((x, y), label, font=font, fill='white')
            result.paste(image.resize((w, h), Image.Resampling.BILINEAR), (x, y+25))
    return result


def guides(folder, stem):
    rows = []
    for name in ('noisy', 'depth', 'motion', 'normal', 'diffuse', 'specular', 'roughness', 'distance', 'fx'):
        path = folder/f'{stem}-{name}.pfm'
        if not path.exists():
            continue
        x = read(path)
        title = name.capitalize()
        if name in ('depth', 'distance'):
            low, high = x[:, :, 0].min(), x[:, :, 0].max()
            title += f'  {low:.4g} to {high:.4g}'
            x = np.repeat((x[:, :, :1]-low)/max(1e-7, high-low), 3, axis=2)
        elif name == 'normal':
            x = .5+.5*x
        elif name == 'motion':
            x = .5+x/16
            title += '  +/-8 px'
        elif name == 'roughness':
            x = np.repeat(x[:, :, :1], 3, axis=2)
        else:
            x = display(x)
        if not rows or len(rows[-1]) == 3:
            rows.append([])
        rows[-1].append((title, picture(x)))
    sheet(rows, stem+'    /    Path guide inspection').save(folder/(stem+'-guides.png'))


def rmse(a, b):
    return float(np.mean((a-b)**2)**.5)


def measure(img, ref):
    a, b = display(img), display(ref)
    weights = [.2126, .7152, .0722]
    return [rmse(img, ref), rmse(a, b), (img@weights).mean()/(ref@weights).mean()-1,
            np.abs(np.diff(a, axis=1)).mean()/np.abs(np.diff(b, axis=1)).mean(), img.max()]


def motion(folder, name, writer):
    import imageio_ffmpeg
    video = None
    previous = None
    cuts = []
    for i in range(64):
        stem = folder/f'{name}-pan-{i}'
        noisy = read(Path(str(stem)+'-noisy.pfm'))
        fx = read(Path(str(stem)+'-fx.pfm'))
        half = read(Path(str(stem)+'-half-fx.pfm'))
        row = [('Fresh 1 spp', picture(display(noisy))), ('Native MetalFX', picture(display(fx))),
               ('50% MetalFX', picture(display(half)))]
        image = sheet([row], f'{name.title()}   /   Frame {i+1:02d} of 64    /    Cut at 49')
        if video is None:
            video = imageio_ffmpeg.write_frames(str(folder/f'{name}.mp4'), image.size, fps=24,
                                                macro_block_size=2, quality=9)
            video.send(None)
        video.send(image.tobytes())
        path = Path(str(stem)+'-held-128.pfm')
        if path.exists():
            ref = read(path)
            delta = display(fx)-display(ref)
            # Error in screen-space changes between matched poses, including disocclusions.
            temporal = rmse(delta, previous) if previous is not None else ''
            previous = delta
            writer.writerow([name, i, rmse(display(noisy), display(ref)), *measure(fx, ref), temporal,
                             rmse(display(half), display(ref))])
            if i in (8, 24, 47, 48, 49, 60):
                cuts.append([(f'Frame {i+1} / 128 spp', picture(display(ref))), row[1],
                             ('Display error x4', picture(4*np.abs(delta)))])
    video.close()
    sheet(cuts, name.title()+'    /    Motion, cut and recovery').save(folder/f'{name}-motion.png')


def main(folder):
    if not (folder/'cornell-held-4096.pfm').exists():
        for stem in ('first', 'move', 'mask', 'material', 'light'):
            guides(folder, stem)
        return
    with (folder/'quality.csv').open('w') as still, (folder/'motion.csv').open('w') as moving:
        writer, temporal = csv.writer(still), csv.writer(moving)
        keys = ['linear_rmse', 'display_rmse', 'luminance_bias', 'horizontal_detail_ratio', 'peak']
        writer.writerow(['scene', 'percent', 'spp', 'control', 'frame', 'plane', *keys])
        temporal.writerow(['scene', 'index', 'raw_display_rmse', *keys, 'change_error', 'half_display_rmse'])
        for name, count in [('cornell', 4096), ('studio', 4096), ('imported', 1024)]:
            ref = read(folder/f'{name}-held-{count}.pfm')
            rows = []
            for scale, percent in enumerate([50, 67, 75, 100]):
                for spp in (1, 2, 4):
                    for control in range(3 if scale == 3 and spp == 1 else 1):
                        for i in (1, 8, 32):
                            tag = f'{name}-{scale}-{spp}-{control}-{i}'
                            for plane in ('noisy', 'fx'):
                                img = read(folder/f'{tag}-{plane}.pfm')
                                if img.shape == ref.shape:
                                    writer.writerow([name, percent, spp, control, i, plane, *measure(img, ref)])
                            if control == 2 and i == 32:
                                guides(folder, tag)
            for spp in (1, 2, 4):
                def tile(key):
                    return picture(display(read(folder/f'{name}-{key}.pfm')))
                rows.append([(f'Raw {spp} spp', tile(f'3-{spp}-0-32-noisy')),
                             ('Native MetalFX', tile(f'3-{spp}-0-32-fx')),
                             ('50% MetalFX', tile(f'0-{spp}-0-32-fx')),
                             (f'Reference {count} spp', picture(display(ref)))])
            sheet(rows, name.title()+'    /    Frame 32    /    0 EV    /    Depth 4').save(folder/f'{name}.png')
            if name != 'imported':
                motion(folder, name, temporal)


if __name__ == '__main__':
    main(Path(sys.argv[1]))
