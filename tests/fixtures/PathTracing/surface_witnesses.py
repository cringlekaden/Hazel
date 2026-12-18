"""Verify the original City and Stride inputs and optionally replay either M4 witness."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import tempfile

from stride import prepare

ROOT = Path(__file__).resolve().parents[3]
PLAYER = ROOT / 'bin/Release-macos-arm64/Nutella/Nutella'
CITY = ROOT / 'examples/EndlessRunner'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify():
    manifest = Path(__file__).with_name('surface_v1.sha256')
    for line in manifest.read_text().splitlines():
        expected, relative = line.split('  ', 1)
        if digest(ROOT / relative) != expected:
            raise ValueError(f'Changed surface witness input {relative}')
    print('PASS original City and Stride inputs', flush=True)


def player(folder, *args, **extra):
    env = dict(os.environ, HAZEL_DATA=str(folder / 'profile'), HAZEL_SAVE_ROOT=str(folder / 'saves'))
    env.update(extra)
    subprocess.run([PLAYER, *args], check=True, cwd=ROOT, env=env)


def reference(folder):
    project = folder / 'stage'
    prepare(project)
    scene = project / 'Assets/Scenes/Stride2.hazel'
    original = scene.read_text()
    token = 'PerspectiveFar: 100\n'
    if original.count(token) != 1:
        raise ValueError('Unexpected Stride projection')
    # Match the owner navigation projection in the disposable fixture only.
    scene.write_text(original.replace(token, 'PerspectiveFar: 1000\n'))
    out = folder / 'still'
    player(folder, '--render-still', '--project', project / 'Stride2.hproj', '--size', '2560x1440',
           '--spp', '256', '--depth', '8', '--format', 'both', '--output', out)
    for name, expected in (
        ('linear.pfm', '245c0f08c594eaf19fbbd91ccb435bbe636e30b2e4f13f8eb2eca5019e1b92a3'),
        ('display.png', 'ac44b809c1a028ae3ab743e59fb4e912269fc5364761422d286f070f0e79ca8b'),
    ):
        if digest(out / name) != expected:
            raise ValueError(f'{name} differs from the M4 T6b reference. Inspect the linear and display outputs.')
    print('PASS original mannequin and copper sphere, exact M4 T6b replay')


def city(folder):
    import shutil
    with tempfile.TemporaryDirectory(dir=folder) as tmp:
        project = Path(tmp) / 'EndlessRunner'
        shutil.copytree(CITY, project)
        scene = project / 'Assets/Scenes/City.hazel'
        original = scene.read_text()
        token = '"AmbientOcclusion": {"Enabled": true'
        if original.count(token) != 1:
            raise ValueError('Unexpected City AO settings')
        for mode in ('on', 'off'):
            if mode == 'off':
                scene.write_text(original.replace(token, token.replace('true', 'false')))
            frames = folder / mode
            frames.mkdir()
            player(folder, '--smoke-test', '--metal', '--project', project / 'EndlessRunner.hproj',
                   HAZEL_OUTPUT_RESOLUTION='960x540', HAZEL_CAPTURE_DRAWABLE_DIR=str(frames),
                   HAZEL_CAPTURE_DRAWABLE_SEQUENCE='1')
    # This is a contribution witness. Angle, leakage and stability need the intermediate buffers.
    name = '16-0-960x540.bgra'
    on, off = ((folder / mode / name).read_bytes() for mode in ('on', 'off'))
    if len(on) != 960 * 540 * 4 or len(off) != len(on):
        raise ValueError('Unexpected drawable extent')
    changed = sum(off[4 * (960 * y + x) + 2] - on[4 * (960 * y + x) + 2] >= 3
                  for y in range(180, 240) for x in range(662, 710))
    if changed == 0:
        raise ValueError('Missing diffuse AO signal in the title athlete region')
    print(f'PASS City frame 16, {changed} pixels darkened by at least three red codes')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--capture', choices=('city', 'reference'))
    parser.add_argument('--out', type=Path, help='New capture directory')
    args = parser.parse_args()
    verify()
    if args.capture:
        if not args.out:
            parser.error('--capture needs --out')
        output = args.out.resolve()
        output.mkdir(parents=True)
        for child in ('saves', 'profile'):
            (output / child).mkdir()
        (city if args.capture == 'city' else reference)(output)
