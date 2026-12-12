#!/usr/bin/env python3
"""Produce experimental Metal shader packages offline; runtime needs no compiler."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import hazel as hz


def produce(configuration, destination, sources=None, force=False):
    hz.macos_toolchain()
    sources = sources or hz.ROOT / 'Hazel/Resources/shaders'
    # The narrow preparation path must rasterize the same positions as forward PBR.
    # Keep this concrete source contract explicit until shader includes are supported.
    forward_vertex = (sources / 'ForwardPBR.glsl').read_text().split('#type fragment', 1)[0]
    for stage in ('DepthPBR', 'TransmissionResolve'):
        vertex = (sources / f'{stage}.glsl').read_text().split('#type fragment', 1)[0]
        if vertex != forward_vertex:
            raise RuntimeError(f'{stage} vertex stage differs from ForwardPBR; update the shared position contract')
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
    tool = hz.binaries(configuration) / 'MetalShaderTools/MetalShaderTools'
    destination.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env['DYLD_LIBRARY_PATH'] = str(hz.mono_prefix() / 'lib')
    producer = '\n'.join(hz.output(['xcrun', 'metal', '--version']).splitlines()[:2]) + '\nSDK=' + hz.output(['xcrun', '--sdk', 'macosx', '--show-sdk-version']) + '\nmetal3.0 -fno-fast-math -mmacosx-version-min=27.0'
    # Compare producer metadata before publishing it; --check uses this fingerprint.
    (destination / 'producer.txt').write_text(producer)
    results = {}
    for source in sorted(sources.glob('*.glsl')):
        if source.stem in ('ExposureHistogram', 'ExposureAdapt'):
            continue  # OpenGL 4.1 raster implementation of the native compute meter.
        for slots in ([16, 32] if source.stem == 'Renderer2D_Quad' else [32]):
            name = source.stem
            variant = name + (f'-{slots}' if name == 'Renderer2D_Quad' else '')
            args = [name, str(slots), str(source.resolve())]
            check = subprocess.run([str(tool), '--check', *args, str(destination.resolve())], env=env, capture_output=True, text=True)
            if check.returncode == 0 and not force:
                results[variant] = 'HIT'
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
            results[variant] = 'REBUILT'
    if len(results) != 22:
        raise RuntimeError('Expected twenty-one raster shaders (twenty-two variant packages)')
    # Dear ImGui uses its upstream MSL directly; no shader source is compiled at runtime.
    source = hz.ROOT / 'Hazel/Resources/shaders/ImGui.metal'
    identity = hashlib.sha256(source.read_bytes() + producer.encode()).hexdigest()
    library = destination / 'ImGui.metallib'
    stamp = destination / 'ImGui.json'
    try:
        cached = json.loads(stamp.read_text())
    except (OSError, ValueError):
        cached = None
    if not force and library.is_file() and cached == {
            'sourceProducer': identity, 'library': hashlib.sha256(library.read_bytes()).hexdigest()}:
        results['ImGui'] = 'HIT'
    else:
        with tempfile.TemporaryDirectory(prefix='.imgui-shader-', dir=destination) as temporary:
            work = Path(temporary)
            (work / 'ImGui.metal').write_bytes(source.read_bytes())
            hz.run(['xcrun', '-sdk', 'macosx', 'metal', '-std=metal3.0', '-fno-fast-math',
                    '-mmacosx-version-min=27.0', '-c', 'ImGui.metal', '-o', 'ImGui.air'], cwd=work)
            hz.run(['xcrun', '-sdk', 'macosx', 'metallib', 'ImGui.air', '-o', 'ImGui.metallib'], cwd=work)
            (work / 'ImGui.metallib').replace(library)
        stamp.write_text(json.dumps({'sourceProducer': identity,
                                    'library': hashlib.sha256(library.read_bytes()).hexdigest()}) + '\n')
        results['ImGui'] = 'REBUILT'
    for name, relative in (('XeGTAO','XeGTAO/XeGTAO.metal'),('TemporalAA','TemporalAA.metal'),('LocalLightCull','LocalLightCull.metal'),('ExposureMeter','ExposureMeter.metal')):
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
            results[name] = 'HIT'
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
            results[name] = 'REBUILT'
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', choices=['Debug', 'Release'], default='Debug')
    parser.add_argument('--build', action='store_true')
    parser.add_argument('--force', action='store_true', help='Regenerate even valid packages, including native-library failures')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.build:
        hz.build(args.config, tests=True, targets=['MetalShaderTools'])
    print(json.dumps(produce(args.config, args.output.resolve(), force=args.force), indent=2))


if __name__ == '__main__':
    main()
