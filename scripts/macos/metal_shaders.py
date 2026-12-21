#!/usr/bin/env python3
"""Build and stage offline Metal shader artifacts."""
import argparse
import ctypes
from dataclasses import dataclass
import fcntl
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import hazel as hz
from slang_shaders import METAL_VARIANTS, SCENE_SHADERS, produce as produce_slang, produce_query
from internal.metal_delivery import checked_path, fail, file_digest, scan, verify

# Declare the legacy inputs explicitly. A missing file must not shrink the expected set.
LEGACY = ('BloomFilter', 'DefocusGather', 'DefocusPrefilter', 'DefocusTile',
          'DisplayOutput', 'EntityOutline', 'EnvironmentSky', 'LensFlare',
          'Renderer2D_Circle', 'Renderer2D_Line', 'Renderer2D_Quad', 'Renderer2D_Text',
          'ScreenReflections', 'ShutterFilter', 'SkyMotion', 'SpatialComposition', 'WorldPresentation')
NATIVE = {'ImGui': 'ImGui.metal', 'XeGTAO': 'XeGTAO/XeGTAO.metal',
          'TemporalAA': 'TemporalAA.metal', 'LocalLightCull': 'LocalLightCull.metal',
          'ExposureMeter': 'ExposureMeter.metal'}
BUILD_FILES = {'producer.txt', *(name+'.json' for name in NATIVE)}


def legacy_variants():
    for name in LEGACY:
        if name == 'Renderer2D_Quad':
            for slots in (16, 32):
                yield name+'-'+str(slots), name, slots
        else:
            yield name, name, 32


def declarations():
    outputs = {}
    seen = set()
    for suffix, variants in (('.hzmetal', [v for v, _, _ in legacy_variants()] + list(SCENE_SHADERS)),
                             ('.metallib', [*NATIVE, *METAL_VARIANTS])):
        for variant in variants:
            if variant.casefold() in seen:
                fail('producer', variant, 'duplicate declaration')
            seen.add(variant.casefold())
            outputs[variant] = variant+suffix
    return outputs


def inputs(sources, tool, phase):
    files = {n+'.glsl' for n in LEGACY} | {n+'.json' for n in SCENE_SHADERS} | set(NATIVE.values())
    actual = {p.relative_to(sources).as_posix() for pattern in ('*.glsl', '*.json', '*.metal', 'XeGTAO/*.metal')
              for p in sources.glob(pattern)}
    if files != actual:
        fail(phase, min(files ^ actual), 'missing or undeclared input')
    paths = [sources/name for name in sorted(files)] + sorted((sources/'Slang').glob('*.slang'))
    paths += [tool, Path(__file__), *(hz.ROOT/'scripts'/rel for rel in (
        'slang_shaders.py', 'internal/shader_interface.py', 'dependencies/slang.json',
        'dependencies/shader-tools.json'))]
    return {p: file_digest(checked_path(p, phase), phase) for p in paths}


@dataclass
class Generation:
    directory: Path
    sources: Path
    tool: Path
    dependencies: dict
    results: dict
    hashes: dict
    stamps: dict

    def recheck(self, phase):
        mismatch = set(declarations().values()) ^ self.hashes.keys()
        if mismatch:
            fail(phase, min(mismatch), 'incomplete or unexpected generation')
        current = inputs(self.sources, self.tool, phase)
        for path in current.keys() | self.dependencies.keys():
            if current.get(path) != self.dependencies.get(path):
                fail(phase, path.name, 'input changed during production or staging')
        verify(self.directory, self.hashes, phase, sidecars=BUILD_FILES)
        for name, digest in self.stamps.items():
            if file_digest(self.directory/name, phase) != digest:
                fail(phase, name, 'producer stamp changed')


def _compile(tool, destination, sources, force, outputs):
    # Bind each result when its own producer has verified the file, before
    # invoking any subsequent compiler. Re-read the entire set before publication.
    results, hashes = {}, {}

    def completed(variant, status):
        name = outputs[variant]
        results[variant] = status
        hashes[name] = file_digest(destination/name, 'producer')

    # Both surface consumers must use the same projection and interpolation.
    vertices = [json.loads((sources/(name+'.json')).read_text())['stages'][0]
                for name in ('ForwardPBR', 'TransmissionResolve')]
    if vertices[0] != vertices[1]:
        raise RuntimeError('Optical vertex contract differs from ForwardPBR')
    def defocus_reconstruction(name):
        source = (sources / f'{name}.glsl').read_text()
        return source.split('// DEFOCUS RECONSTRUCTION\n', 1)[1].split('// END DEFOCUS RECONSTRUCTION', 1)[0]
    if defocus_reconstruction('BloomFilter') != defocus_reconstruction('WorldPresentation'):
        raise RuntimeError('Depth of field reconstruction differs between bloom and world presentation')
    shutter = []
    for name in ('BloomFilter', 'WorldPresentation', 'DefocusPrefilter'):
        source = (sources / f'{name}.glsl').read_text()
        shutter.append(source.split('// SHUTTER RECONSTRUCTION\n', 1)[1].split('// END SHUTTER RECONSTRUCTION', 1)[0])
    if len(set(shutter)) != 1:
        raise RuntimeError('Shutter reconstruction differs across the world optical passes')
    env = os.environ.copy()
    producer = '\n'.join(hz.output(['xcrun', 'metal', '--version']).splitlines()[:2]) + '\nSDK=' + hz.output(['xcrun', '--sdk', 'macosx', '--show-sdk-version']) + '\nmetal3.0 -fno-fast-math -mmacosx-version-min=27.0'
    # Compare producer metadata before publishing it; --check uses this fingerprint.
    (destination / 'producer.txt').write_text(producer)
    for variant, name, slots in legacy_variants():
        source = sources/(name+'.glsl')
        args = [name, str(slots), str(source.resolve())]
        check = subprocess.run([str(tool), '--check', *args, str(destination.resolve())], env=env, capture_output=True, text=True)
        if check.returncode == 0 and not force:
            completed(variant, 'HIT')
            continue
        print(f'Rebuilding {variant}: {check.stderr.strip()}', flush=True)
        with tempfile.TemporaryDirectory(prefix='.metal-shader-', dir=destination) as temporary:
            work = Path(temporary)
            (work / 'producer.txt').write_text(producer)
            hz.run([tool, '--translate', *args, work], env=env)
            for stage in ('vertex', 'fragment'):
                stem = variant + '.' + stage
                # Stable relative input names avoid checkout paths in emitted libraries.
                command = ['xcrun', '-sdk', 'macosx', 'metal', '-std=metal3.0', '-fno-fast-math', '-mmacosx-version-min=27.0', '-c', stem + '.metal', '-o', stem + '.air']
                compiled = subprocess.run(command, cwd=work, capture_output=True, text=True)
                if compiled.returncode or 'warning:' in compiled.stderr:
                    raise RuntimeError(f'{variant} {stage}: {compiled.stdout}{compiled.stderr}')
                hz.run(['xcrun', '-sdk', 'macosx', 'metallib', stem + '.air', '-o', stem + '.metallib'], cwd=work)
            hz.run([tool, '--pack', *args, work], env=env)
            # The C++ packer validates before its own atomic rename. This
            # second same-filesystem rename publishes the completed package.
            (work / (variant + '.hzmetal')).replace(destination / (variant + '.hzmetal'))
        completed(variant, 'REBUILT')
    for name in SCENE_SHADERS:
        recipe = sources/(name+'.json')
        spec = json.loads(recipe.read_bytes())
        if spec['name'] != name or spec['variant'] != 'mesh':
            fail('producer', recipe.name, 'recipe declares a different output')
        status, _ = produce_slang(destination, 'metal', sources/'Slang', force, recipe, verifier=tool)
        completed(name, status)
    for name, relative in NATIVE.items():
        # Narrow native compute libraries have no runtime compiler dependency.
        source = sources / relative
        identity = hashlib.sha256(source.read_bytes() + producer.encode()).hexdigest()
        library = destination / (name+'.metallib')
        stamp = destination / (name+'.json')
        try:
            cached = json.loads(stamp.read_text())
        except (OSError, ValueError):
            cached = None
        if not force and library.is_file() and cached == {
                'sourceProducer': identity, 'library': hashlib.sha256(library.read_bytes()).hexdigest()}:
            completed(name, 'HIT')
        else:
            with tempfile.TemporaryDirectory(prefix='.'+name.lower()+'-shader-', dir=destination) as temporary:
                work = Path(temporary)
                (work / (name+'.metal')).write_bytes(source.read_bytes())
                compiled = subprocess.run(['xcrun', '-sdk', 'macosx', 'metal', '-std=metal3.0', '-fno-fast-math',
                        '-mmacosx-version-min=27.0', '-c', name+'.metal', '-o', name+'.air'], cwd=work, capture_output=True, text=True)
                if compiled.returncode or 'warning:' in compiled.stderr:
                    raise RuntimeError(f'{name}: {compiled.stdout}{compiled.stderr}')
                hz.run(['xcrun', '-sdk', 'macosx', 'metallib', name+'.air', '-o', (name+'.metallib')], cwd=work)
                (work / (name+'.metallib')).replace(library)
            stamp.write_text(json.dumps({'sourceProducer': identity,
                                        'library': hashlib.sha256(library.read_bytes()).hexdigest()}) + '\n')
            completed(name, 'REBUILT')
    for variant in METAL_VARIANTS:
        completed(variant, produce_query(destination, 'metal', sources/'Slang', force, variant))
    if results.keys() != outputs.keys():
        fail('producer', min(results.keys() ^ outputs.keys()), 'incomplete generation')
    return results, hashes


def _previous(directory, allowed, phase):
    checked_path(directory, phase)
    return scan(directory, allowed, phase) if directory.exists() else None


def _publish(candidate, directory, before, after, allowed, phase):
    current = _previous(directory, allowed, phase)
    if current != before:
        old, new = before or {}, current or {}
        changed = sorted(n for n in old.keys() | new.keys() if old.get(n) != new.get(n))
        fail(phase, changed[0] if changed else '', 'destination changed during staging')
    if after == before:
        return
    # A single Darwin directory exchange keeps the previous generation intact
    # until every input, candidate and destination check succeeds. The caller's
    # temporary directory then owns only the superseded, known set.
    if before is None:
        candidate.rename(directory)
        return
    candidate.chmod(directory.stat().st_mode & 0o777)
    rename = ctypes.CDLL(None, use_errno=True).renamex_np
    rename.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint]
    rename_swap = 0x00000002  # Darwin <sys/stdio.h> RENAME_SWAP
    if rename(os.fsencode(candidate), os.fsencode(directory), rename_swap):
        fail(phase, '', 'atomic directory exchange failed: '+os.strerror(ctypes.get_errno()))


def generation(configuration, destination, sources=None, force=False):
    hz.macos_toolchain()
    directory = checked_path(destination, 'producer')
    directory.parent.mkdir(parents=True, exist_ok=True)
    sources = checked_path(sources or hz.ROOT/'Hazel/Resources/shaders', 'producer')
    tool = hz.binaries(configuration)/'MetalShaderTools/MetalShaderTools'
    dependencies = inputs(sources, tool, 'producer')
    outputs = declarations()
    allowed = set(outputs.values()) | BUILD_FILES
    if directory == hz.ROOT/'build/metal-stage'/configuration:
        allowed.add('stage.lock')  # earlier caches stored their lock inside the generation
    before = _previous(directory, allowed, 'producer')
    with tempfile.TemporaryDirectory(prefix='.generation-', dir=directory.parent) as work:
        candidate = Path(work)
        for name in before or ():
            if name != 'stage.lock':
                shutil.copy2(directory/name, candidate/name)
        results, hashes = _compile(tool, candidate, sources, force, outputs)
        stamps = {name: file_digest(candidate/name, 'producer') for name in BUILD_FILES}
        record = Generation(candidate, sources, tool, dependencies, results, hashes, stamps)
        record.recheck('producer')
        _publish(candidate, directory, before, {**hashes, **stamps}, allowed, 'producer')
        record.directory = directory
        return record


def produce(configuration, destination, sources=None, force=False):
    return generation(configuration, destination, sources, force).results


def stage_artifacts(configuration, destination):
    """Serialize Xcode post-build and dispatcher access to the developer cache."""
    phase = f'{Path(destination).absolute().parents[2].name} {configuration} host stage'
    directory = checked_path(destination, phase)
    directory.parent.mkdir(parents=True, exist_ok=True)
    cache = checked_path(hz.ROOT/'build/metal-stage'/configuration, phase)
    cache.parent.mkdir(parents=True, exist_ok=True)
    lock = cache.with_suffix('.lock')
    with os.fdopen(os.open(lock, os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600), 'r+') as stream:
        fcntl.flock(stream, fcntl.LOCK_EX)
        # Old host stages can still contain the build stamps. A successful
        # stage always contains runtime files only.
        allowed = set(declarations().values()) | BUILD_FILES
        before = _previous(directory, allowed, phase)
        record = generation(configuration, cache)
        with tempfile.TemporaryDirectory(prefix='.stage-', dir=directory.parent) as work:
            candidate = Path(work)
            for name in record.hashes:
                shutil.copy2(record.directory/name, candidate/name)
            record.recheck(phase)
            verify(candidate, record.hashes, phase)
            _publish(candidate, directory, before, record.hashes, allowed, phase)
        return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', choices=['Debug', 'Release'], default='Debug')
    parser.add_argument('--build', action='store_true')
    parser.add_argument('--force', action='store_true', help='Regenerate even valid packages, including native-library failures')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.build:
        hz.build(args.config, tests=True, targets=['MetalShaderTools'])
    print(json.dumps(produce(args.config, args.output, force=args.force), indent=2))


if __name__ == '__main__':
    main()
