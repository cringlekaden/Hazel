"""Production package, dependency graph and physical interface regression."""
import argparse
import json
from pathlib import Path
import shutil
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[3]/'scripts'))
from slang_shaders import ROOT, SOURCE, RECIPE, HOST, produce, digest, require


def exercise(target, output):
    with tempfile.TemporaryDirectory(prefix='shader edit é ') as temporary:
        work = Path(temporary)
        sources = work/'Slang'
        shutil.copytree(SOURCE, sources)
        recipe = work/'MotionPBR.json'
        shutil.copyfile(RECIPE, recipe)
        cache = work/'stage cache'
        suffix = '.hzmetal' if target == 'metal' else '.hzspirv'
        package = work/('MotionPBR'+suffix)
        verifier = ROOT/'bin/Release-macos-arm64/MetalShaderTools/MetalShaderTools' if target == 'metal' else None

        def build():
            return produce(work, target, sources, recipe=recipe, cache=cache, verifier=verifier)

        def reject(message):
            previous = package.read_bytes()
            try:
                build()
            except (ValueError, RuntimeError) as exc:
                if message not in str(exc):
                    raise
                print('EXPECTED', str(exc))
            else:
                raise RuntimeError('Accepted invalid ' + message)
            require('last-good package', digest(package.read_bytes()), digest(previous))

        cold, first = build()
        require('cold', cold, 'REBUILT')
        original = package.read_bytes()
        mtime = package.stat().st_mtime_ns
        require('verified reuse', build(), ('HIT', first))
        require('warm package rewrite', package.stat().st_mtime_ns, mtime)
        output.mkdir(parents=True, exist_ok=True)
        depth = work/'DepthPBR.json'
        shutil.copyfile(RECIPE.parent/depth.name, depth)
        def depth_build():
            return produce(work, target, sources, recipe=depth, cache=cache, verifier=verifier)
        result, depth_first = depth_build()
        require('depth cold', result, 'REBUILT')
        require('depth reuse', depth_build(), ('HIT', depth_first))
        shutil.copyfile(work/('DepthPBR'+suffix), output/('DepthPBR'+suffix))
        def surface_build(name):
            manifest = work/(name+'.json')
            shutil.copyfile(RECIPE.parent/manifest.name, manifest)
            return produce(work, target, sources, recipe=manifest, cache=cache, verifier=verifier)

        stages = {**first, **depth_first}
        for name in ('AmbientPBR', 'ForwardPBR', 'TransmissionResolve'):
            result, records = surface_build(name)
            require(name+' cold', result, 'REBUILT')
            require(name+' reuse', surface_build(name), ('HIT', records))
            if 'surfaceVS' in stages:
                require('shared surface vertex', records['surfaceVS']['outputs'], stages['surfaceVS']['outputs'])
            for entry, record in records.items():
                stages.setdefault(entry, record)
            shutil.copyfile(work/(name+suffix), output/(name+suffix))
        for entry, record in stages.items():
            folder = output/target/entry
            folder.mkdir(parents=True, exist_ok=True)
            for file in record['outputs']:
                shutil.copyfile(cache/'libraries'/record['identity']/file, folder/file)
        shutil.copyfile(package, output/package.name)
        (output/target/'stages.json').write_text(json.dumps(stages, indent=2))

        scattering = sources/'Scattering.slang'
        original_math = scattering.read_text()
        scattering.write_text(original_math + '\n// physical scattering edit\n')
        changed, edited = surface_build('ForwardPBR')
        require('physical edit', changed, 'REBUILT')
        require('unchanged surface vertex', edited['surfaceVS'], stages['surfaceVS'])
        require('independent optical resolve', surface_build('TransmissionResolve')[0], 'HIT')
        scattering.write_text(original_math)

        # Both raster consumers must reject a remap which no longer fits the host slice.
        bindings = sources/'SurfaceBindings.slang'
        original_bindings = bindings.read_text()
        bindings.write_text(original_bindings.replace('slots[5]', 'slots[6]'))
        for name in ('ForwardPBR', 'TransmissionResolve'):
            path = work/(name+suffix)
            before = path.read_bytes()
            try:
                surface_build(name)
            except ValueError as error:
                if ('remap layout' if target == 'metal' else 'binding 10 block size') not in str(error):
                    raise
                print('EXPECTED', str(error))
            else:
                raise RuntimeError(name+' accepted an oversized remap')
            require(name+' last-good library', digest(path.read_bytes()), digest(before))
        bindings.write_text(original_bindings)

        # A transitive import reaches only one stage. A shared record reaches both.
        material = sources/'Material.slang'
        material.write_text(material.read_text() + '\n// edited physical module\n')
        changed, edited = build()
        require('transitive edit', changed, 'REBUILT')
        require('unaffected vertex', edited['motionVS'], first['motionVS'])
        if edited['motionFS'] == first['motionFS']:
            raise RuntimeError('Fragment ignored changed transitive dependency')
        _, depth_edited = depth_build()
        require('depth unaffected vertex', depth_edited['depthVS'], depth_first['depthVS'])
        if depth_edited['depthFS'] == depth_first['depthFS']:
            raise RuntimeError('Depth ignored opacity dependency')
        scene = sources/'Scene.slang'
        scene.write_text(scene.read_text() + '\n// edited shared record\n')
        _, both = build()
        if any(both[e] == edited[e] for e in both):
            raise RuntimeError('Shared record did not invalidate both stages')

        material.write_text('public float4 invalid( {')
        reject('Material.slang')
        shutil.copyfile(SOURCE/material.name, material)
        shutil.copyfile(SOURCE/scene.name, scene)
        build()
        require('retry deterministic digest', digest(package.read_bytes()), digest(original))

        fs = sources/'MotionFragment.slang'
        canonical = fs.read_text()
        fs.write_text(canonical.replace('binding(4,0)', 'binding(7,0)').replace('register(t4)', 'register(t7)'))
        reject('binding')
        fs.write_text(canonical)
        surface = sources/'Surface.slang'
        surface.write_text(surface.read_text().replace('float4 base;', 'float4 padding; public float4 base;'))
        reject('layout' if target == 'metal' else 'block size')
        shutil.copyfile(SOURCE/surface.name, surface)

        if verifier:
            spec = json.loads(RECIPE.read_bytes())
            spec['abi'] += 1
            recipe.write_text(json.dumps(spec))
            reject('interface ABI')
            shutil.copyfile(RECIPE, recipe)
        # A structural edit must never replace the shipping variant. Compile an
        # isolated feature switch under a separate identity and check its reuse.
        spec = json.loads(RECIPE.read_bytes())
        spec.update(variant='probe', defines=['HZ_TEST_VARIANT'])
        recipe.write_text(json.dumps(spec))
        fs.write_text(canonical.replace('output.entity = objectData.identity.x;',
                                       '#ifdef HZ_TEST_VARIANT\n    output.entity = -objectData.identity.x;\n'
                                       '#else\n    output.entity = objectData.identity.x;\n#endif'))
        variant = produce(work, target, sources, recipe=recipe, cache=cache)
        require('structural build', variant[0], 'REBUILT')
        if (variant[1]['motionFS']['outputs'] == first['motionFS']['outputs'] or
                not (work/('MotionPBR-probe'+suffix)).exists()):
            raise RuntimeError('Variant did not change compiled stage')
        require('variant hit', produce(work, target, sources, recipe=recipe, cache=cache)[0], 'HIT')
        require('shipping variant untouched', digest(package.read_bytes()), digest(original))
        fs.write_text(canonical)
        shutil.copyfile(RECIPE, recipe)
        package.write_bytes(b'truncated')
        require('damaged package', build()[0], 'REBUILT')
        require('repaired digest', digest(package.read_bytes()), digest(original))
        library = cache/'libraries'/first['motionVS']['identity']/('motionVS.metallib' if verifier else 'motionVS.spv')
        library.write_bytes(b'corrupt cache')
        build()
        require('cache repair', digest(library.read_bytes()), first['motionVS']['outputs'][library.name])
        require('final digest', digest(package.read_bytes()), digest(original))
        print('PASS', target, digest(original))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    for target in (['metal','spirv'] if HOST == 'Darwin-arm64' else ['spirv']):
        exercise(target, args.output)
