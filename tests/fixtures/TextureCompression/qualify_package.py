"""Qualify a relocated Apple Nutella texture package on both backends."""
import argparse
from pathlib import Path
import tempfile
from zipfile import ZipFile

import hazel as hz
from internal.package_tests import extract_verified
from macos.qualification import product_acceptance


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path)
    parser.add_argument('evidence', type=Path)
    args = parser.parse_args()
    evidence = args.evidence.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    with ZipFile(args.archive) as package:
        project = [name for name in package.namelist() if '/Resources/Project/' in name]
        if any('/source/' in name or Path(name).suffix in ('.ktx2', '.gltf', '.glb', '.bin', '.png') for name in project):
            raise RuntimeError('Texture example package included an original source resource')
        for suffix in ('.htex', '.tga', '.hmat', '.hgeom'):
            if not any(name.endswith(suffix) for name in project):
                raise RuntimeError('Missing cooked project resource '+suffix)
        (evidence/'project-inventory.txt').write_text('\n'.join(project)+'\n')
    sdk = hz.dotnet.sdk_path(hz.ROOT)
    with tempfile.TemporaryDirectory(prefix='Hazel texture verification café ') as temp:
        directory = Path(temp)
        app = extract_verified(args.archive.resolve(), directory/'Relocated Nutella é')/'Nutella.app'
        for metal, forced, selection in [(True, False, 'Metal BC supported'),
                                         (False, False, 'BPTC unavailable'),
                                         (True, True, 'forced RGBA8')]:
            profile = directory / selection
            profile.mkdir()
            product_acceptance('Nutella', app, profile, evidence, sdk, metal=metal, force_cooked_rgba8=forced)
            backend = ('Metal' if metal else 'OpenGL') + ('-ForcedRGBA8' if forced else '')
            log = (evidence/f'Nutella-Smoke-{backend}.log').read_text()
            if log.count(selection) != 4:
                raise RuntimeError(f'{backend} did not bind four cooked images using {selection}')


if __name__ == '__main__':
    main()
