"""Recheck both completed host stages and optionally local Mac archives without restaging."""
import argparse
import hashlib
from pathlib import Path
import shutil
import stat
import sys
import tempfile
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import hazel as hz
from internal.export_archive import validate_names
from internal.metal_delivery import validate_manifest, verify
from macos.metal_shaders import generation


def archive_shaders(path, expected):
    """Check delivered shader members against the live producer, never the ZIP's own list."""
    with zipfile.ZipFile(path) as package, tempfile.TemporaryDirectory() as temp:
        members = package.infolist()
        validate_names([m.orig_filename for m in members])
        roots = set()
        for member in members:
            if not stat.S_ISREG(member.external_attr >> 16) or member.filename != member.orig_filename:
                raise RuntimeError(f'{path.name}: unsafe member {member.orig_filename!r}. Rebuild the archive.')
            if '/shaders/metal/' in member.filename:
                roots.add(member.filename.split('/shaders/metal/')[0])
        if len(roots) != 1:
            raise RuntimeError(f'{path.name}: missing or ambiguous Metal tree. Rebuild the archive.')
        root = roots.pop()
        parts = root.split('/')[1:]
        if '/'.join(parts) not in ('Hazelnut.app/Contents/Resources', 'Nutella.app/Contents/Resources',
                                  'HazelAuthoringTools/Runtime/Nutella.app/Contents/Resources'):
            raise RuntimeError(f'{path.name}: unexpected shader location {root}. Rebuild the archive.')
        tree = root + '/shaders/'
        files = {member.filename[len(tree):] for member in members if member.filename.startswith(tree)}
        difference = files ^ {'XeGTAO/LICENSE', *('metal/'+name for name in expected)}
        if difference:
            raise RuntimeError(f'{path.name}: invalid shaders/{min(difference)}. Rebuild the archive.')
        prefix = tree + 'metal/'
        for member in members:
            if member.filename.startswith(prefix):
                filename = member.filename[len(prefix):]
                with package.open(member) as source, (Path(temp)/filename).open('xb') as output:
                    shutil.copyfileobj(source, output)
        verify(Path(temp), expected, path.name + ' extraction')


def controls(stage, expected):
    """Inject drift only into a disposable copy, including artifacts outside the old comparison."""
    with tempfile.TemporaryDirectory() as scratch:
        root = Path(scratch).resolve()
        for name in expected:
            (root/name).write_bytes((stage/name).read_bytes())
        verify(root, expected, 'control')
        def reject(label, manifest=expected):
            try:
                verify(root, manifest, label)
            except RuntimeError:
                return
            raise RuntimeError('Accepted invalid Metal delivery: ' + label)

        line, library = root/'Renderer2D_Line.hzmetal', root/'ImGui.metallib'
        original, native = line.read_bytes(), library.read_bytes()
        for label, data in [('altered', original[:-1]+bytes([original[-1]^1])),
                            ('truncated', original[:-1]), ('swapped', native)]:
            line.write_bytes(data)
            reject(label)
        line.write_bytes(original)
        library.unlink()
        reject('missing standalone')
        library.symlink_to(line)
        reject('linked')
        library.unlink()
        library.write_bytes(native)
        (root/'extra.metallib').write_bytes(native)
        reject('unexpected')
        (root/'extra.metallib').unlink()
        for bad in [line.name.lower(), '../escape.metallib']:
            try:
                validate_manifest({**expected, bad: expected[line.name]}, 'control')
            except RuntimeError:
                continue
            raise RuntimeError('Accepted ambiguous or unsafe shader path')
        reject('wrong generation', {**expected, line.name: hashlib.sha256(native).hexdigest()})
        verify(root, expected, 'restored control')


def staging_control(config, receipt):
    """A corrupted incoming file must leave an earlier complete stage untouched."""
    from unittest.mock import patch
    from macos.metal_shaders import stage_artifacts
    with tempfile.TemporaryDirectory() as scratch:
        root = Path(scratch).resolve()/'Fixture/Resources/shaders/metal'
        root.mkdir(parents=True)
        copy = shutil.copy2
        for name in receipt.hashes:
            copy(receipt.directory/name, root/name)

        def damage(source, destination):
            copy(source, destination)
            if destination.name == 'ImGui.metallib':
                destination.write_bytes(b'incomplete')

        with patch('macos.metal_shaders.generation', return_value=receipt), patch.object(shutil, 'copy2', damage):
            try:
                stage_artifacts(config, root)
            except RuntimeError as error:
                if 'ImGui.metallib SHA-256 mismatch' not in str(error):
                    raise
            else:
                raise RuntimeError('Published an incomplete shader stage')
        verify(root, receipt.hashes, 'previous stage')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', choices=['Debug', 'Release'], default='Release')
    parser.add_argument('archives', type=Path, nargs='*')
    args = parser.parse_args()
    with hz.build_lock():
        receipt = generation(args.config, hz.ROOT/'build/metal-shaders'/args.config)
        stages = {host: hz.binaries(args.config)/host/'Resources/shaders/metal'
                  for host in ('Hazelnut', 'Nutella')}
        for host, stage in stages.items():
            verify(stage, receipt.hashes, host + ' host stage')
        controls(stages['Nutella'], receipt.hashes)
        staging_control(args.config, receipt)
        for path in args.archives:
            archive_shaders(path, receipt.hashes)
        receipt.recheck('final producer')
        for host, stage in stages.items():
            verify(stage, receipt.hashes, host + ' final stage')
        print(f'PASS {len(receipt.hashes)} Metal artifacts, both {args.config} hosts, '
              f'{len(args.archives)} archives and negative controls')


if __name__ == '__main__':
    main()
