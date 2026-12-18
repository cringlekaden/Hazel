"""Decode PFM and PNG independently, using the existing CPU presentation oracle."""
from pathlib import Path
import sys
import numpy as np
from PIL import Image
from reconstruction import display, read


def check(folder):
    lines = (folder / 'render.txt').read_text().splitlines()
    fields = {line.split()[0]: line.split()[1:] for line in lines}
    width, height = map(int, fields['size'])
    stops = float(fields['display'][-1])
    raw = read(folder / 'linear.pfm')
    assert raw.shape == (height, width, 3) and raw.max() > 0
    assert (raw >= 0).all()
    with Image.open(folder / 'display.png') as encoded:
        assert encoded.format == 'PNG' and encoded.size == (width, height)
        png = np.asarray(encoded.convert('RGB'))
    maximum, differing = 0, 0
    for y in range(0, height, 64):
        rows = slice(y, y + 64)
        oracle = display(raw[rows].astype(np.float64) * (2.0 ** stops))
        delta = np.abs(np.rint(255 * oracle).astype(np.int16) - png[rows])
        maximum = max(maximum, delta.max())
        differing += np.count_nonzero(delta)
    assert maximum <= 1, maximum
    print(f'PASS {folder} {width}x{height} {fields["spp"][0]} spp '
          f'peak={raw.max():.8g} stops={stops} byte max={maximum} differing={differing}/{png.size}')


if __name__ == '__main__':
    for name in sys.argv[1:]:
        check(Path(name))
