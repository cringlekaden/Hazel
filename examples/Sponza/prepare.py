"""Restore full-resolution cooked mips with the checkout's matching producer."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def digest(path):
    with path.open('rb') as stream:
        result = hashlib.sha256()
        for block in iter(lambda: stream.read(1 << 20), b''):
            result.update(block)
        return result.hexdigest()


def prepare(project, tool):
    models = project/'Assets/Models'
    expected = json.loads((project/'textures.json').read_text())
    restored = 0
    verified = set()
    for source in sorted(models.glob('*/source/Source.gltf')):
        for index, image in enumerate(json.loads(source.read_text(encoding='utf8')).get('images', [])):
            name = image.get('uri', '')
            if not name.endswith('.ktx2'):
                continue
            if name != Path(name).name or name not in expected:
                raise ValueError(f'Unknown texture {name}')
            encoded, cooked = expected[name]
            target = source.parents[1]/'images'/f'{index}.htex'
            original = source.parent/name
            if digest(original) != encoded:
                raise ValueError(f'Source changed: {original}')
            if not target.exists():
                target.parent.mkdir(exist_ok=True)
                with tempfile.TemporaryDirectory(dir=target.parent) as work:
                    candidate = Path(work)/target.name
                    subprocess.run([tool, 'cook-texture', original, candidate], check=True)
                    if digest(candidate) != cooked:
                        raise ValueError(f'Producer mismatch: {original}')
                    os.link(candidate, target)
                restored += 1
            elif digest(target) != cooked:
                raise ValueError(f'Existing output differs, preserved: {target}')
            verified.add(name)
    if missing := expected.keys() - verified:
        raise ValueError(f'Missing texture sources: {sorted(missing)}')
    print(f'Restored {restored} textures, verified all 4K mips.')


if __name__ == '__main__':
    root = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tool', type=Path, help='Path to the matching HazelProject executable')
    args = parser.parse_args()
    if not args.tool:
        sys.path.insert(0, str(root.parents[1]/'scripts'))
        import hazel
        args.tool = hazel.binaries('Release')/'HazelProject'/('HazelProject' + hazel.EXECUTABLE_SUFFIX)
    prepare(root, args.tool.resolve())
