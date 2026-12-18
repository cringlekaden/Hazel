"""City at native 960x540. Run with --out NEW_DIRECTORY after the Release Nutella build.

This checks contributions and frame matching on the original authored player.
It cannot establish linear energy, edge quality or actual display cadence.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import tempfile

from surface_witnesses import CITY, PLAYER, digest, player, verify


def disable(scene, setting):
    token = f'"{setting}": {{"Enabled": true'
    if scene.count(token) != 1:
        raise ValueError(f'Unexpected City {setting} settings')
    return scene.replace(token, token.replace('true', 'false'))


def measure(folder):
    rows = []
    modes = ('on', 'off', 'unshadowed')
    poses = {name: set() for name in modes}
    for frame in range(16, 64):
        name = f'{frame}-0-960x540.bgra'
        images = [(folder / mode / name).read_bytes() for mode in modes]
        if any(len(image) != 960 * 540 * 4 for image in images):
            raise ValueError(f'Invalid drawable extent at {frame}')
        on, off, clear = images
        for mode, image in zip(modes, images):
            crop = b''.join(image[4 * (y * 960 + 590) + 2:4 * (y * 960 + 820):4]
                            for y in range(110, 460))
            if not any(crop):
                raise ValueError(f'Black athlete region at {frame} in {mode}')
            poses[mode].add(hashlib.sha256(crop).digest())
        # Removing occlusion cannot darken this orange shirt. A shifted pose
        # generally breaks that invariant on at least one pixel.
        dark = sun = 0
        for y in range(150, 310):
            for x in range(610, 790):
                i = 4 * (y * 960 + x)
                b, g, r = off[i:i+3]
                if r <= 145 or g >= 135 or b >= 75:
                    continue
                ambient = r - on[i+2]
                shadow = clear[i+2] - r
                if min(ambient, shadow) < -1:
                    raise ValueError(f'Reversed contribution or unmatched pose at frame {frame}, {x},{y}')
                dark += ambient >= 3
                sun += shadow >= 3
        if not dark:
            raise ValueError(f'Missing diffuse AO at frame {frame}')
        if not sun:
            raise ValueError(f'Missing direct shadow contribution at frame {frame} with AO disabled')
        rows.append(dict(frame=frame, ao=dark, shadow=sun))
    if any(len(values) < 2 for values in poses.values()):
        raise ValueError('Frozen runner')
    return dict(distinctCrops={name: len(values) for name, values in poses.items()}, rows=rows)


def capture(output):
    verify()
    output.mkdir(parents=True)
    with tempfile.TemporaryDirectory(dir=output) as tmp:
        project = Path(tmp) / 'EndlessRunner'
        shutil.copytree(CITY, project)
        scene = project / 'Assets/Scenes/City.hazel'
        authored = scene.read_text()
        off = disable(authored, 'AmbientOcclusion')
        for name, text in [('on', authored), ('off', off), ('unshadowed', disable(off, 'Shadows'))]:
            scene.write_text(text)
            folder = output / name
            folder.mkdir()
            player(folder, '--smoke-test', '--metal', '--project', project / 'EndlessRunner.hproj',
                   HAZEL_OUTPUT_RESOLUTION='960x540', HAZEL_CAPTURE_DRAWABLE_DIR=str(folder),
                   HAZEL_CAPTURE_DRAWABLE_SEQUENCE='1')
    result = measure(output)
    result.update(player=digest(PLAYER), script=digest(CITY / 'Assets/Scripts/Binaries/EndlessRunner.dll'))
    (output / 'contributions.json').write_text(json.dumps(result, indent=2) + '\n')
    print('PASS City fixed-step AO and direct shadow contributions', result['distinctCrops'], 'distinct runner crops')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True)
    capture(parser.parse_args().out.resolve())
