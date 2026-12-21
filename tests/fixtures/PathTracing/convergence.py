"""Linear PFM metrics plus the WorldPresentation neutral and sRGB reference."""
from array import array
from math import isfinite, sqrt
from pathlib import Path
from statistics import mean
import struct
import sys
import zlib


def read(path):
    with path.open('rb') as f:
        assert f.readline().strip() == b'PF'
        width, height = map(int, f.readline().split())
        assert float(f.readline()) == -1
        data = array('f')
        data.fromfile(f, width*height*3)
        if sys.byteorder != 'little':
            data.byteswap()
    assert all(isfinite(v) and v >= 0 for v in data)
    return width, height, data


def display(rgb):
    floor = min(rgb)
    offset = floor-6.25*floor*floor if floor < .08 else .04
    values = [v-offset for v in rgb]
    top = max(values)
    if top >= .76:
        compressed = 1-.0576/(top-.52)
        saturation = 1/(1+.15*(top-compressed))
        values = [compressed*(1-saturation*(1-v/top)) for v in values]
    return bytes(round(255*(12.92*v if v < .0031308 else 1.055*v**(1/2.4)-.055)) for v in values)


def png(path):
    w, h, rgb = read(path)

    def chunk(kind, data):
        return struct.pack('>I', len(data))+kind+data+struct.pack('>I', zlib.crc32(kind+data))

    scanlines = bytearray()
    for y in reversed(range(h)):
        scanlines.append(0)
        for i in range(3*w*y, 3*w*(y+1), 3):
            scanlines.extend(display(rgb[i:i+3]))
    path.with_suffix('.png').write_bytes(
        b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))+
        chunk(b'sRGB', b'\x00')+chunk(b'IDAT', zlib.compress(scanlines))+chunk(b'IEND', b''))


def main(folder):
    w, h, reference = read(folder/'reference-2048.pfm')
    last = float('inf')
    for n in (4, 64, 256):
        errors = []
        for seed in (17, 313, 4903, 17341):
            x, y, data = read(folder/f'seed{seed}-{n}.pfm')
            assert (w, h) == (x, y)
            errors.append(mean((a-b)**2 for a, b in zip(data, reference)))
        rmse = sqrt(mean(errors))
        print('spp', n, 'linear RMSE', rmse, 'individual', [round(sqrt(e), 5) for e in errors])
        assert rmse < last
        last = rmse
    direct = read(folder/'direct-256.pfm')[2]
    print('mean radiance depth 1 / depth 4', mean(direct), mean(reference))
    assert mean(reference) > mean(direct)
    for name, x in [('left floor', 18), ('right floor', 70)]:
        # PFM rows start at the bottom.
        region = [(j*w+i)*3 for i in range(x, x+8) for j in range(8, 15)]
        indirect = [mean(reference[k+c]-direct[k+c] for k in region) for c in range(3)]
        print(name, 'indirect RGB', indirect)
        assert indirect[0 if x < w/2 else 1] > max(indirect[2], 0)
    for name in ('reference-2048', 'direct-256', 'studio-128', 'large-128', 'imported-64'):
        png(folder/(name+'.pfm'))
    if (folder/"cornell-display-4096.pfm").exists():
        png(folder/"cornell-display-4096.pfm")
    print('PASS convergence and indirect color')


if __name__ == '__main__':
    main(Path(sys.argv[1]))
