"""Offline stage producer. Only the selected target's finished package goes to the player."""
import argparse
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import time

from internal.shader_interface import check_metal, check_spirv, require
from internal.slang_toolchain import HOST, PINS, ROOT, VERSION, compiler, digest

SOURCE = ROOT/'Hazel/Resources/shaders/Slang'
SCENE_SHADERS = ('MotionPBR', 'DepthPBR', 'AmbientPBR', 'ForwardPBR', 'TransmissionResolve')
RECIPE = SOURCE.parent/'MotionPBR.json'


def canonical(obj):
    return json.dumps(obj, sort_keys=True, separators=(',', ':')).encode()


def publish(path, data, verifier=None):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=path.parent) as temp:
        incoming = Path(temp)/path.name
        incoming.write_bytes(data)
        if verifier:
            run(ROOT, verifier, '--verify-direct', incoming)
        incoming.replace(path)


def run(work, *args):
    command = list(map(str, args))
    result = subprocess.run(command, cwd=work, text=True, capture_output=True)
    if result.returncode or result.stderr.strip():
        raise RuntimeError(f"{' '.join(command)}\n{result.stdout}{result.stderr}")
    if 'warning[' in result.stdout or 'warning:' in result.stdout:
        raise RuntimeError(f"{' '.join(command)}\n{result.stdout}")
    return result.stdout


def tool_identity(target):
    tools = {}
    if target == 'metal':
        if HOST != 'Darwin-arm64':
            raise RuntimeError('Metal libraries require native Apple Silicon Xcode')
        from internal.macos_toolchain import select
        select(ROOT)
        tools['metal'] = run(ROOT, 'xcrun', 'metal', '--version').splitlines()[:2]
        tools['sdk'] = run(ROOT, 'xcrun', '--sdk', 'macosx', '--show-sdk-build-version').strip()
    else:
        for cmd, flag in [('spirv-val','--version'), ('spirv-cross','--revision'), ('spirv-dis','--version')]:
            version = subprocess.check_output([cmd, flag], text=True, stderr=subprocess.STDOUT).splitlines()[0]
            if PINS.get(cmd, PINS['spirv-val']) not in version:
                raise RuntimeError(f'{cmd} {version}: expected Vulkan SDK 1.4.341.0 tools')
            tools[cmd] = version
    return tools


def compile_stage(cli, src, work, spec, stage, target):
    name = stage['entry']
    path = name == 'integratePaths'
    guided = 'HZ_GUIDES=1' in spec['defines']
    directional = 'HZ_DIRECTIONAL=1' in spec['defines']
    reach = spec.get('reach', 0)
    streams = (3 if guided else 2)*reach
    config = spec['targets'][target]
    args = [cli, stage['source'], '-entry', name, '-stage', stage['stage'], *spec['flags'],
            *['-D'+d for d in spec['defines']], '-target', target, '-depfile', work/'inputs.d']
    if target == 'metal':
        run(src, *args, '-reflection-json', work/'layout.json', '-o', work/(name+'.metal'))
        layout = json.loads((work/'layout.json').read_text())
        if name == 'skinVertices':
            require('skin threads', layout['entryPoints'][0]['threadGroupSize'], [64,1,1])
            require('skin bindings', [(p['name'],p['binding']['index']) for p in layout['parameters']],
                    [('bind',0),('palette',1),('outputStream',2),('sizes',3)])
        elif stage['source'] == 'Solar.slang':
            require('solar group', layout['entryPoints'][0]['threadGroupSize'], [8,8,1])
            require('solar bindings', [(v['name'], v['binding']['index']) for v in layout['parameters']],
                    [('samples',0),('view',1),('before',2),('history',3),('point',0),('plane',1),('result',2)])
        elif stage['stage'] == 'compute':
            require('ray group', layout['entryPoints'][0]['threadGroupSize'], [32,1,1])
            params = layout['parameters']
            require('ray bindings', [(p['name'],p['binding']['index']) for p in params],
                    [(n,i) for i,n in enumerate(('camera','sides','failure','scene','sections','reprojection',
                     'resources','sources','sky'))] + [(n,i) for i,n in enumerate(('meanImage','projectedDepth',
                     'motion','worldNormal','diffuse','specular','roughness','guideScalar'))] if guided else
                    [('camera',0),('sides',1),('sums',2),('scene',3),('sections',4),('previous',5),
                     ('resources',6),('sources',7),('sky',8),('failure',9),('meanImage',0)] if path else
                    [('rays',0),('sides',1),('hits',2),('scene',3)] +
                    ([('sections',4),('surfaces',5),('resources',6)] if reach else []) +
                    ([('receiverPoint',0),('receiverPlane',1),('visibilityOut',2)] if directional else []))
            if directional:
                require('directional textures', [(p['type']['baseShape'],p['type'].get('access','read'))
                        for p in params[7:]], [('texture2D','read'),('texture2D','read'),('texture2D','readWrite')])
            if reach:
                require('surface offsets', [[f['binding']['offset'] for f in params[i]['type']['resultType']['fields']]
                        for i in ((4,) if path or directional else (4,5))], [[0,64,128,144,160]] + ([] if path or directional else [list(range(0,400,16))]))
                require('surface strides', [p['type']['resultType']['sizes'][0]['value'] for p in params[4:6]], [240,16 if path else 4 if directional else 400])
                fields = params[6]['type']['elementType']['fields']
                require('typed reach', [(f['name'], f['type']['elementCount'], f['binding']['offset'],
                        f['binding']['elementStride']) for f in fields],
                        [('images',reach,0,8), ('states',16,8*reach,8),
                         ('streams',streams,8*(reach+16),8), ('records',reach,8*(streams+reach+16),8)])
            require('TLAS', params[3]['type']['baseShape'], 'accelerationStructure')
            require('ray strides', [p['type']['resultType']['sizes'][0]['value'] for p in params[:3]], [176 if guided else 208,4,4 if guided else 16] if path else [48,4,4 if directional else 32])
            if path:
                require('light strides', [p['type']['resultType']['sizes'][0]['value'] for p in params[7:9]], [16,32])
            require('ray offsets', [[f['binding']['offset'] for f in params[i]['type']['resultType']['fields']]
                                    for i in ((0,7,8) if path else (0,) if directional else (0,2))],
                    [list(range(0,176 if guided else 208,16)),[0],[0,16,20,24]] if path else [[0,16,32]] if directional else [[0,16,32],[0,16]])
        else:
            check_metal(spec, stage, layout)
        run(work, 'xcrun', '-sdk', 'macosx', 'metal', '-std='+config['profile'],
            '-mmacosx-version-min='+config['minimum'], '-Werror', '-fno-fast-math',
            *(['-ffp-contract=off'] if name == 'skinVertices' else []),
            '-c', name+'.metal', '-o', name+'.air')
        run(work, 'xcrun', '-sdk', 'macosx', 'metallib', name+'.air', '-o', name+'.metallib')
        outputs = ['layout.json', name+'.metal', name+'.metallib']
    else:
        spv = name+'.spv'
        run(src, *args, '-profile', config['profile'], '-o', work/spv)
        run(work, 'spirv-val', '--target-env', config['minimum'], spv)
        assembly = run(work, 'spirv-dis', spv)
        layout = run(work, 'spirv-cross', spv, '--reflect')
        if name == 'skinVertices':
            require('precise skin arithmetic', 'NoContraction' in assembly, True)
            info = json.loads(layout)
            require('skin buffers', sorted((b['set'],b['binding'],b.get('readonly',False),
                    info['types'][b['type']]['members'][0]['array_stride']) for b in info['ssbos']),
                    [(0,0,True,4),(0,1,True,16),(0,2,False,4),(0,3,True,8)])
        elif stage['stage'] == 'compute':
            info = json.loads(layout)
            require('inline ray query', 'OpCapability RayQueryKHR' in assembly and
                    'OpRayQueryTerminateKHR' in assembly, True)
            if path:
                require('resolved mean', sorted((b['set'],b['binding']) for b in info['images']),
                        [(0,i) for i in range(8,16)] if guided else [(0,9)])
            if directional:
                require('receiver textures', sorted((b['set'],b['binding'],b['type'])
                        for b in info['separate_images'] if b['set']==0), [(0,6,'texture2D'),(0,7,'texture2D')])
                require('visibility output', [(b['set'],b['binding'],b['format']) for b in info['images']], [(0,8,'rgba16f' if 'HZ_MIRROR=1' in spec['defines'] else 'r8')])
                require('directional group', info['entryPoints'][0]['workgroup_size'], [32,1,1])
                require('directional stats', 'OpAtomicIAdd' in assembly, True)
            require('ray buffers', sorted((b['set'],b['binding'],b.get('readonly',False),
                    info['types'][b['type']]['members'][0]['array_stride']) for b in info['ssbos']),
                    [(0,0,True,176 if guided else 208),(0,1,True,4),(0,2,False,4 if guided else 16),(0,4,True,240),(0,5,True,16),
                     (0,6,True,16),(0,7,True,32)] + ([] if guided else [(0,8,False,4)]) + [(1,2,True,4),(1,3,True,1152)] if path else
                    [(0,0,True,48),(0,1,True,4),(0,2,False,4 if directional else 32)] +
                    ([(0,4,True,240),(0,5,False,4 if directional else 400),(1,2,True,4),(1,3,True,1152)] if reach else []))
            if reach:
                require('divergent surface', all(op in assembly for op in ('StorageBufferArrayNonUniformIndexing',
                        'SampledImageArrayNonUniformIndexing','OpImageSampleExplicitLod')),True)
                require('typed reach', sorted((b['set'],b['binding'],b['array']) for group in
                        ('separate_images','separate_samplers','ssbos') for b in info[group] if b['set']==1),
                        [(1,0,[reach]),(1,1,[16]),(1,2,[streams]),(1,3,[reach])])
            require('TLAS', [(b['set'],b['binding']) for b in info['acceleration_structures']], [(0,3)])
        else:
            check_spirv(spec, stage, json.loads(layout), assembly)
        (work/'layout.json').write_text(layout)
        (work/'module.asm').write_text(assembly)
        outputs = ['layout.json', 'module.asm', spv]
    # Only local Slang modules are admitted. Compile a snapshot and use the compiler's
    # dependency list, including transitive imports. Never guess imports with a source parser.
    deps = (work/'inputs.d').read_text().split(': ', 1)[1].strip().replace('\\ ', ' ')
    prefix = src.as_posix() + '/'
    paths = deps.replace('\\', '/').replace(prefix, '').split()
    if stage['source'] not in paths or any(not re.fullmatch(r'[A-Za-z0-9_]+\.slang', p) for p in paths):
        raise ValueError(f'Unsupported {name} module dependencies: {deps}')
    return {p: digest((src/p).read_bytes()) for p in paths}, outputs


def stage_cache(cli, src, cache, spec, stage, producer, target, force):
    entry = stage['entry']
    key = digest(canonical([spec, stage, producer, target]))
    index = cache/'dependencies'/(key+'.json')
    if not force:
        try:
            record = json.loads(index.read_bytes())
            deps = record['modules']
            identity = digest(canonical([key, deps, record['outputs']]))
            folder = cache/'libraries'/identity
            if (identity == record['identity'] and stage['source'] in deps and
                    all(digest((src/p).read_bytes()) == sha for p, sha in deps.items()) and
                    all(digest((folder/p).read_bytes()) == sha for p, sha in record['outputs'].items())):
                return record, 'HIT'
        except (OSError, ValueError, KeyError, TypeError, AttributeError):
            pass
    with tempfile.TemporaryDirectory(dir=cache) as temp:
        work = Path(temp)
        deps, files = compile_stage(cli, src, work, spec, stage, target)
        outputs = {p:digest((work/p).read_bytes()) for p in files}
        identity = digest(canonical([key, deps, outputs]))
        for p in files:
            publish(cache/'libraries'/identity/p, (work/p).read_bytes())
        record = dict(identity=identity, modules=deps, outputs=outputs)
        publish(index, canonical(record))
        return record, 'REBUILT'


def produce(destination, target, sources=SOURCE, force=False, recipe=RECIPE, cache=None, verifier=None):
    start = time.perf_counter()
    cli = compiler()
    recipe_bytes = recipe.read_bytes()
    spec = json.loads(recipe_bytes)
    require('shader manifest schema', spec['schema'], 1)
    for key in ('name', 'variant'):
        if not re.fullmatch(r'[A-Za-z0-9_-]+', spec[key]):
            raise ValueError('Invalid shader ' + key)
    require('raster stages', [s['stage'] for s in spec['stages']], ['vertex','fragment'])
    require('varying link', spec['stages'][0]['outputs'], spec['stages'][1]['inputs'])
    # Structural definitions are compile-time switches, never numeric material values.
    if spec['name'] != 'ForwardPBR':
        require('specialization for mesh ABI 2', spec['specialization'], [])
    require('unsupported native hooks', spec['nativeSpecialization'], [])
    manifest = canonical(spec)
    name = spec['name']
    cache = (cache or ROOT/'build/shader-cache'/target).resolve()
    cache.mkdir(parents=True, exist_ok=True)
    producer = dict(slang=VERSION, archive=PINS['archives'][HOST][1], tools=tool_identity(target),
                    implementation=[digest(path.read_bytes()) for path in
                                    (Path(__file__), ROOT/'scripts/internal/shader_interface.py')])
    statuses, records, modules, binaries = {}, {}, {}, []
    with tempfile.TemporaryDirectory(dir=cache) as temp:
        src = Path(temp).resolve()
        for path in sources.glob('*.slang'):
            shutil.copyfile(path, src/path.name)
        for stage in spec['stages']:
            entry = stage['entry']
            record, statuses[entry] = stage_cache(cli, src, cache, spec, stage, producer, target, force)
            records[entry] = record
            modules.update(record['modules'])
            filename = entry + ('.metallib' if target == 'metal' else '.spv')
            data = (cache/'libraries'/record['identity']/filename).read_bytes()
            if digest(data) != record['outputs'][filename]:
                raise ValueError('Changed shader cache entry: ' + filename)
            binaries.append(data)
    if recipe.read_bytes() != recipe_bytes or any(digest((sources/p).read_bytes()) != sha for p, sha in modules.items()):
        raise ValueError('Slang sources changed during compilation, retry')
    dependencies = ''.join(f'{sha} {p}\n' for p,sha in sorted(modules.items())).encode()
    profile = f"Hazel-Slang-{VERSION}-{target}-1".encode()
    provenance = f"{VERSION} {producer['archive']}\n".encode() + canonical(producer['tools'])
    fields = [profile, name.encode(), manifest, dependencies, provenance, *binaries]
    payload = b''.join(struct.pack('<I',len(field))+field for field in fields)
    magic = b'HZMETAL2' if target == 'metal' else b'HZSPIRV1'
    package = magic + digest(payload).encode() + payload
    stem = name + ('' if spec['variant']=='mesh' else '-'+spec['variant'])
    path = destination/(stem + ('.hzmetal' if target == 'metal' else '.hzspirv'))
    changed = force or not path.is_file() or path.read_bytes() != package
    if changed:
        publish(path, package, verifier)
    elif verifier:
        run(ROOT, verifier, '--verify-direct', path)
    print(json.dumps(dict(shader=stem, target=target, stages=statuses, bytes=len(package),
                          ms=round((time.perf_counter()-start)*1000,2), published=changed)))
    return ('REBUILT' if changed else 'HIT'), records


RAY_VARIANTS = {'Skin': 0, 'RayQuery': 0, 'RaySurface32': 32, 'RaySurface256': 256, 'Directional256': 256, 'Mirror256': 256, 'PathTrace256': 256, 'PathTraceGuided256': 256}


SOLAR_FILTERS = ('temporalSun', 'resolveSun', 'resolveMirrorSun')
METAL_VARIANTS = {**RAY_VARIANTS, 'SolarDirectional256': 256, 'SolarMirror256': 256,
                  **dict.fromkeys(SOLAR_FILTERS, 0)}


def produce_query(destination, target, sources=SOURCE, force=False, variant='RayQuery'):
    reach = (METAL_VARIANTS if target == 'metal' else RAY_VARIANTS)[variant]
    # Standalone compute libraries use the same staging path as LocalLightCull.
    spec = dict(flags=['-O3','-matrix-layout-column-major','-fp-mode','precise'], reach=reach, defines=[f'HZ_REACH={reach}'] if reach else [],
                targets=dict(metal=dict(profile='metal4.0',minimum='27.0'),
                             spirv=dict(profile='sm_6_6+spirv_1_5',minimum='vulkan1.2')))
    if variant.startswith('Solar'):
        spec['defines'].append('HZ_SOLAR=1')
    if variant in ('Mirror256', 'SolarMirror256'):
        spec['defines'].append('HZ_MIRROR=1')
    if variant in ('Directional256','Mirror256','SolarDirectional256','SolarMirror256'):
        spec['defines'].append('HZ_DIRECTIONAL=1')
    path = variant.startswith('PathTrace')
    if path:
        spec['defines'].append('HZ_PATH=1')
    if variant == 'PathTraceGuided256':
        spec['defines'].append('HZ_GUIDES=1')
    stage = dict(source='RayQuery.slang', entry='integratePaths' if path else 'inspectRays', stage='compute')
    if variant in SOLAR_FILTERS:
        stage = dict(source='Solar.slang', entry=variant, stage='compute')
        if variant == 'resolveMirrorSun':
            spec['defines'].append('MIRROR=1')
    if variant == 'Skin':
        stage = dict(source='Skin.slang', entry='skinVertices', stage='compute')
    cache = ROOT/'build/shader-cache'/target
    cache.mkdir(parents=True, exist_ok=True)
    producer = dict(slang=VERSION, archive=PINS['archives'][HOST][1], tools=tool_identity(target),
                    implementation=digest(Path(__file__).read_bytes()))
    with tempfile.TemporaryDirectory(dir=cache) as temp:
        src = Path(temp).resolve()
        for path in sources.glob('*.slang'):
            shutil.copyfile(path, src/path.name)
        record, status = stage_cache(compiler(), src, cache, spec, stage, producer, target, force)
    suffix = '.metallib' if target == 'metal' else '.spv'
    name = stage['entry']+suffix
    data = (cache/'libraries'/record['identity']/name).read_bytes()
    require('ray library', digest(data), record['outputs'][name])
    for module, sha in record['modules'].items():
        require(module, digest((sources/module).read_bytes()), sha)
    path = destination/(variant+suffix)
    if force or not path.is_file() or data != path.read_bytes():
        publish(path, data)
        return 'REBUILT'
    return status


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', choices=['metal','spirv','both'], default='both' if HOST=='Darwin-arm64' else 'spirv')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--force', action='store_true')
    parser.add_argument('--query', action='store_true', help='Build only the scene ray compute kernel')
    args = parser.parse_args()
    for backend in (['spirv','metal'] if args.target=='both' else [args.target]):
        if args.query:
            for variant in (METAL_VARIANTS if backend == 'metal' else RAY_VARIANTS):
                print(backend, variant, produce_query(args.output, backend, force=args.force, variant=variant))
            continue
        for name in SCENE_SHADERS:
            produce(args.output, backend, force=args.force, recipe=SOURCE.parent/(name+'.json'))
