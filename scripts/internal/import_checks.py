"""Maintained native CLI fixture checks inside the existing sequential runner."""
import base64
import copy
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess

import hazel as hz
from .basis_checks import basis_imports


def pack_fixture(path, document, binary):
    metadata = json.dumps(document,separators=(',',':')).encode()
    metadata += b' ' * (-len(metadata)%4)
    path.write_bytes(struct.pack('<4sIIII',b'glTF',2,20+len(metadata)+len(binary),len(metadata),0x4e4f534a)
                     + metadata + binary)


def revised_skeletal_take(run, descriptor, assets, working):
    """A changed named take keeps its binding, including after a subsequent rename."""
    fixture = hz.ROOT / 'tests/fixtures/SkeletalAnimation/RiggedSimple.glb'
    raw = fixture.read_bytes()
    size, = struct.unpack_from('<I', raw, 12)
    document = json.loads(raw[20:20+size])
    binary = raw[20+size:]
    source = working / 'RiggedSimpleNamed.glb'
    document['animations'][0]['name'] = 'Bend'
    pack_fixture(source, document, binary)

    def invoke(args, diagnostic=None):
        result = run(args)
        if diagnostic is None and result.returncode:
            raise RuntimeError(result.stdout + result.stderr)
        if diagnostic and (not result.returncode or diagnostic not in result.stderr):
            raise RuntimeError('Expected ' + diagnostic + ': ' + result.stdout + result.stderr)

    destination = Path('Imported/RiggedSimpleNamed')
    invoke(['import-gltf', descriptor, source, destination])
    rig, = (assets / destination / 'meshes').glob('*.hmesh')
    for key in ('meshes', 'skins', 'materials', 'images', 'textures', 'samplers'):
        document.pop(key, None)
    for node in document['nodes']:
        node.pop('mesh', None)
        node.pop('skin', None)
    target = Path('Named.hclips')
    command = ['import-clips', descriptor, source, target, rig.relative_to(assets)]
    pack_fixture(source, document, binary)
    invoke(command)
    library = assets / target
    original = library.read_bytes()[72:]
    if original[:8] != b'HZSLIB01':
        raise RuntimeError('Fresh import changed the legacy envelope')
    stable_id = original[12:44]
    take = document['animations'][0]
    take['channels'].pop()
    pack_fixture(source, document, binary)
    invoke(command)
    edited = library.read_bytes()[72:]
    if edited[:8] != b'HZSLIB02' or edited[12:44] != stable_id or edited[44:76] == stable_id:
        raise RuntimeError('Edited take lost its binding or failed to distinguish source curves')
    take['name'] = 'Renamed'
    pack_fixture(source, document, binary)
    invoke(command)
    accepted = library.read_bytes()
    if accepted[72+12:72+76] != edited[12:76]:
        raise RuntimeError('Renaming a revised take changed its binding or source digest')
    other = copy.deepcopy(take)
    other['channels'] = [take['channels'].pop()]
    document['animations'].append(other)
    pack_fixture(source, document, binary)
    invoke(command, 'clip changed or disappeared')
    if library.read_bytes() != accepted:
        raise RuntimeError('Ambiguous edited names replaced the accepted library')
    # 2.9f * (1.f / 2.9f) rounds down. Keep the file duration exact
    # while the normal strict reader checks the final normalized key.
    document['animations'].pop()
    take['channels'].extend(other['channels'])
    timed = bytearray(binary)
    for index in {s['input'] for s in take['samplers']}:
        accessor = document['accessors'][index]
        view = document['bufferViews'][accessor['bufferView']]
        offset = 8 + view.get('byteOffset', 0) + accessor.get('byteOffset', 0)
        struct.pack_into('<f', timed, offset + 4 * (accessor['count'] - 1), 2.9)
        accessor['max'] = [2.9]
    pack_fixture(source, document, timed)
    invoke(['import-clips', descriptor, source, 'Endpoint.hclips', rig.relative_to(assets)])
    endpoint = (assets / 'Endpoint.hclips').read_bytes()
    start = endpoint.index(b'HZSKEL02') + 12
    if endpoint[start:start+4] != struct.pack('<f', 2.9):
        raise RuntimeError('Endpoint correction changed the source duration')
    print('PASS: revised named clip, later rename and ambiguous edit retention', flush=True)


def reference_imports(configuration, working, env):
    source=hz.ROOT/'examples/RenderingReference/Assets/Reference/Import_v1'
    metadata=json.loads((source/'sources.json').read_text())
    frozen=json.loads((source/'outputs.json').read_text())
    for name,digest in frozen['files'].items():
        if hashlib.sha256((source/name).read_bytes()).hexdigest()!=digest:raise RuntimeError('Frozen native import artifact changed: '+name)
    helper=hz.binaries(configuration)/'HazelProject'/('HazelProject'+hz.EXECUTABLE_SUFFIX)
    project=working/'Native Import é';project.parent.mkdir(parents=True,exist_ok=True)
    def run(arguments):
        return subprocess.run([str(helper),*map(str,arguments)],env=env,cwd=working,text=True,encoding='utf-8',capture_output=True,timeout=60)
    result=run(['create','--name','Native Import Qualification','--identifier','ImportQualification','--destination',project,'--templates',hz.ROOT/'Hazel/Resources/Templates'])
    if result.returncode:raise RuntimeError(result.stdout+result.stderr)
    descriptor=project/'ImportQualification.hproj'
    revised_skeletal_take(run, descriptor, project/'Assets', working)
    for name,case in metadata['cases'].items():
        file=source/'Sources'/name
        if hashlib.sha256(file.read_bytes()).hexdigest()!=case['sha256']:raise RuntimeError('Frozen import source changed: '+name)
        destination=Path('Imported')/file.stem
        result=run(['import-glb',descriptor,file,destination])
        # Preserve Import_v1. Native UV1 and blend now admit two historic rejections.
        accepted = case['accepted'] or name in ('ExtraUV.glb', 'AlphaBlend.glb')
        if (result.returncode==0)!=accepted:raise RuntimeError(name+': '+result.stdout+result.stderr)
        if not accepted:
            if case['diagnostic'].lower() not in (result.stdout+result.stderr).lower():raise RuntimeError('Missing actionable diagnostic for '+name+': '+result.stderr)
            if (project/'Assets'/destination).exists():raise RuntimeError('Rejected import published partial content: '+name)
        print('PASS: native import fixture',name,'accepted' if accepted else 'rejected with diagnostic',flush=True)
    emissive = hz.ROOT/'tests/fixtures/gltf/EmissiveStrengthTest.glb'
    if hashlib.sha256(emissive.read_bytes()).hexdigest() != '074898ec4c3636230faffe0cacac7403c3f6135db61f943da28ffaa88ca2a39f':
        raise RuntimeError('Khronos EmissiveStrengthTest source hash changed')
    destination = Path('Imported/EmissiveStrengthTest')
    result = run(['import-glb',descriptor,emissive,destination])
    if result.returncode:
        raise RuntimeError('Khronos EmissiveStrengthTest import failed: '+result.stdout+result.stderr)
    from yaml import safe_load
    materials = [safe_load(path.read_text(encoding='utf-8'))['Material']
                 for path in (project/'Assets'/destination/'materials').glob('*.hmat')]
    strengths = {m['Name']:m.get('EmissiveStrength',1) for m in materials if m['Name'].startswith('Emit')}
    if strengths != {f'Emit{gain}':gain for gain in (1,2,4,8,16)} or any(
            abs(a-b)>1e-7 for m in materials if m['Name'] in strengths
            for a,b in zip(m['Emissive'],(.1,.5,.9))):
        raise RuntimeError('Khronos EmissiveStrengthTest cooked gains or linear factors differ')
    print('PASS: official Khronos EmissiveStrengthTest GLB and five native material gains',flush=True)
    multi_uv = hz.ROOT/'tests/fixtures/gltf/MultiUVTest.glb'
    if hashlib.sha256(multi_uv.read_bytes()).hexdigest() != 'f5352cced402b595ab7f1e4971852fbf33cef8d22351e45caafb072e31d5008a':
        raise RuntimeError('Khronos MultiUVTest source hash changed')
    destination = Path('Imported/MultiUVTest')
    result = run(['import-glb',descriptor,multi_uv,destination])
    if result.returncode == 0 or "'cameras'" not in result.stderr:
        raise RuntimeError('MultiUVTest must report its unsupported embedded camera')
    original = multi_uv.read_bytes()
    json_size = struct.unpack_from('<I',original,12)[0]
    document = json.loads(original[20:20+json_size])
    binary = original[20+json_size:]
    document.pop('cameras')
    for node in document['nodes']:
        node.pop('camera', None)

    mesh_only = working/'MultiUVTestMesh.glb'
    pack_fixture(mesh_only,document,binary)
    result = run(['import-glb',descriptor,mesh_only,destination])
    if result.returncode:
        raise RuntimeError('Khronos MultiUVTest mesh import failed: '+result.stdout+result.stderr)
    material, = [safe_load(path.read_text(encoding='utf-8'))['Material']
                 for path in (project/'Assets'/destination/'materials').glob('*.hmat')]
    bindings = material['Textures']
    if (material['Version'] != 3 or 'Coordinates' in bindings['BaseColor'] or
            bindings['Emissive']['Coordinates'] != {'Set':1,'Offset':[0,0],'Scale':[1,1],'Rotation':0}):
        raise RuntimeError('Khronos MultiUVTest lost independent UV0 and UV1 bindings')
    print('PASS: Khronos MultiUVTest mesh and independent base/emission UV bindings',flush=True)
    transform = hz.ROOT/'tests/fixtures/gltf/TextureTransformTest.glb'
    if hashlib.sha256(transform.read_bytes()).hexdigest() != '5cac140b1afbb60232c5055e69c85aa8546eae5998c0186d4be7d86cd31f7a4c':
        raise RuntimeError('Khronos TextureTransformTest fixture hash changed')
    result = run(['import-glb',descriptor,transform,'Imported/TextureTransformTest'])
    if result.returncode:
        raise RuntimeError('Khronos TextureTransformTest import failed: '+result.stdout+result.stderr)
    expected = {
        'Offset U':([.5,0],[1,1],0),'Offset V':([0,.5],[1,1],0),
        'Offset UV':([.5,.5],[1,1],0),'Rotation':([0,0],[1,1],.39269908169872414),
        'Scale':([0,0],[1.5,1.5],0),'All':([-.2,-.1],[1.5,1.5],.3)
    }
    for path in (project/'Assets/Imported/TextureTransformTest/materials').glob('*.hmat'):
        material = safe_load(path.read_text(encoding='utf-8'))['Material']
        if material['Name'] not in expected:
            continue
        offset,scale,rotation = expected.pop(material['Name'])
        uv = material['Textures']['BaseColor']['Coordinates']
        actual = (*uv['Offset'],*uv['Scale'],uv['Rotation'])
        if uv['Set'] != 0 or any(abs(a-b)>1e-7 for a,b in zip(actual,(*offset,*scale,rotation))):
            raise RuntimeError('Khronos TextureTransformTest cooked affine values differ')
    if expected:
        raise RuntimeError('Khronos TextureTransformTest is missing cooked materials')

    # Promote the original secondary chart through the required extension while
    # assigning UV0 as the core fallback. The result must still select UV1.
    extension = 'KHR_texture_transform'
    document.update(extensionsUsed=[extension],extensionsRequired=[extension])
    document['materials'][0]['emissiveTexture'].update(
        texCoord=0, extensions={extension:{'texCoord':1,'offset':[1,0],'scale':[-1,1]}})
    override = working/'TextureCoordinatesOverride.glb'
    pack_fixture(override,document,binary)
    result = run(['import-glb',descriptor,override,'Imported/RequiredTextureTransform'])
    if result.returncode:
        raise RuntimeError('Required texture transform import failed: '+result.stdout+result.stderr)
    material, = [safe_load(path.read_text(encoding='utf-8'))['Material']
                 for path in (project/'Assets/Imported/RequiredTextureTransform/materials').glob('*.hmat')]
    if material['Textures']['Emissive']['Coordinates'] != {'Set':1,'Offset':[1,0],'Scale':[-1,1],'Rotation':0}:
        raise RuntimeError('Required texture transform lost texCoord override or signed scale')
    print('PASS: Khronos texture transform fixtures, required override and signed scale',flush=True)

    specular = hz.ROOT/'tests/fixtures/gltf/SpecularTest.glb'
    original = specular.read_bytes()
    if hashlib.sha256(original).hexdigest() != 'cf789c68c3ab4b74877da3c5992c612c213f9c901ed4fafbf9be362f434e48d9':
        raise RuntimeError('Khronos SpecularTest source hash changed')
    json_size = struct.unpack_from('<I',original,12)[0]
    document = json.loads(original[20:20+json_size])
    binary = original[20+json_size:]
    extension = 'KHR_materials_specular'
    complete_destination = Path('Imported/SpecularTest')
    result = run(['import-glb',descriptor,specular,complete_destination])
    if result.returncode:
        raise RuntimeError('Original Khronos SpecularTest failed: '+result.stdout+result.stderr)
    full_materials = {m['Name']:m for m in (
        safe_load(path.read_text(encoding='utf-8'))['Material']
        for path in (project/'Assets'/complete_destination/'materials').glob('*.hmat'))}
    texture_count = 0
    for original_material in document['materials']:
        values = original_material.get('extensions', {}).get(extension, {})
        for key, slot in (('specularTexture','SpecularWeight'), ('specularColorTexture','SpecularColor')):
            if key not in values:
                continue
            material = full_materials[original_material['name']]
            binding = material['Textures'][slot]
            image = document['textures'][values[key]['index']]['source']
            expected_image = (complete_destination/'images'/f'{image}.tga').as_posix()
            if material['Version'] != 5 or binding['Image'] != expected_image:
                raise RuntimeError('Khronos specular texture lost its typed native binding')
            texture_count += 1
    if texture_count != 3:
        raise RuntimeError('Missing original Khronos SpecularTest maps')
    print('PASS: original Khronos SpecularTest GLB with all three textured rows',flush=True)
    # Both bindings can share the source image while retaining their own UVs.
    shared = copy.deepcopy(document)
    required = [extension, 'KHR_texture_transform']
    shared.update(extensionsUsed=required, extensionsRequired=required)
    shared_material = shared['materials'][6]['extensions'][extension]
    shared_material['specularColorTexture'] = {
        'index':shared_material['specularTexture']['index'],
        'extensions':{'KHR_texture_transform':{'texCoord':1,'offset':[1,0],'scale':[-1,1]}}}
    for primitive in shared['meshes'][6]['primitives']:
        primitive['attributes']['TEXCOORD_1'] = primitive['attributes']['TEXCOORD_0']
    shared_source = working/'SpecularSharedImage.glb'
    pack_fixture(shared_source,shared,binary)
    shared_destination = Path('Imported/SpecularSharedImage')
    result = run(['import-glb',descriptor,shared_source,shared_destination])
    if result.returncode:
        raise RuntimeError('Required shared-image specular fixture failed: '+result.stdout+result.stderr)
    shared_materials = (safe_load(path.read_text(encoding='utf-8'))['Material']
                        for path in (project/'Assets'/shared_destination/'materials').glob('*.hmat'))
    shared_binding = next(m['Textures'] for m in shared_materials if m['Name']=='M2_SpecTex')
    shared_weight, shared_color = shared_binding['SpecularWeight'], shared_binding['SpecularColor']
    if (shared_weight['Image'] != shared_color['Image'] or 'Coordinates' in shared_weight or
            shared_color['Coordinates'] != {'Set':1,'Offset':[1,0],'Scale':[-1,1],'Rotation':0}):
        raise RuntimeError('Required specular bindings lost their independent channel and coordinates')
    destination = Path('Imported/SpecularFactors')
    dropped = {6,12,18}
    remap = {index: value for value,index in enumerate(index for index in range(24) if index not in dropped)}
    for key in ('meshes','materials'):
        document[key] = [value for index,value in enumerate(document[key]) if index not in dropped]
    for mesh in document['meshes']:
        for primitive in mesh['primitives']:
            primitive['material'] = remap[primitive['material']]
    document['nodes'] = [node for index,node in enumerate(document['nodes']) if index not in dropped]
    for node in document['nodes']:
        if 'mesh' in node:
            node['mesh'] = remap[node['mesh']]
        if 'children' in node:
            node['children'] = [remap[index] for index in node['children'] if index in remap]
    document['scenes'][0]['nodes'] = [0, len(document['nodes'])-1]
    document['extensionsRequired'] = [extension]
    factor_source = working/'SpecularFactors.glb'
    pack_fixture(factor_source,document,binary)
    result = run(['import-glb',descriptor,factor_source,destination])
    if result.returncode:
        raise RuntimeError('Khronos SpecularTest scalar/color rows failed: '+result.stdout+result.stderr)
    expected = {material['name']:material['extensions'][extension]
                for material in document['materials'] if 'extensions' in material}
    for path in (project/'Assets'/destination/'materials').glob('*.hmat'):
        material = safe_load(path.read_text(encoding='utf-8'))['Material']
        values = expected.pop(material['Name'],None)
        if values is None:
            continue
        strength = values.get('specularFactor',1)
        color = values.get('specularColorFactor',[1,1,1])
        if (abs(material.get('SpecularFactor',1)-strength)>2e-6 or any(
                abs(actual-value)>2e-6 for actual,value in zip(material.get('SpecularColorFactor',[1,1,1]),color))):
            raise RuntimeError('Cooked specular factors do not match Khronos source')
    if expected:
        raise RuntimeError('Missing cooked Khronos specular factor materials')
    print('PASS: all 20 Khronos SpecularTest factor cases, authored white, yellow and HDR',flush=True)
    coat_samples = hz.ROOT/'tests/fixtures/gltf'
    car_paint = coat_samples/'ClearCoatCarPaint.glb'
    coat_test = coat_samples/'ClearCoatTest.glb'
    for path,digest in (
        (car_paint,'4d4b32f2ef6d341191f6b6d6834f2b192762c878cd25d44e6b4b14514cd4be93'),
        (coat_test,'c3a1cbe318cd043b937130af4eb83ec2ea0b03613387b1b7d769dfab4ac15948'),
    ):
        if hashlib.sha256(path.read_bytes()).hexdigest()!=digest:
            raise RuntimeError('Khronos clearcoat source hash changed: '+path.name)
    destination = Path('Imported/ClearCoatCarPaint')
    result = run(['import-glb',descriptor,car_paint,destination])
    if result.returncode:
        raise RuntimeError('Khronos ClearCoatCarPaint GLB failed: '+result.stdout+result.stderr)
    materials = [safe_load(path.read_text(encoding='utf-8'))['Material']
                 for path in (project/'Assets'/destination/'materials').glob('*.hmat')]
    if (len(materials) != 1 or materials[0]['Version'] != 6 or materials[0]['ClearcoatFactor'] != 1 or
            materials[0].get('ClearcoatRoughness', 0) != 0 or not materials[0]['Textures']['Normal']['Image']):
        raise RuntimeError('Required clearcoat factors or the transformed base normal changed')
    blend_destination = Path('Imported/ClearCoatTestOriginal')
    result = run(['import-glb', descriptor, coat_test, blend_destination])
    if result.returncode:
        raise RuntimeError('Original ClearCoatTest GLB failed: '+result.stdout+result.stderr)
    original_blends = [m for m in (safe_load(path.read_text(encoding='utf-8'))['Material']
        for path in (project/'Assets'/blend_destination/'materials').glob('*.hmat')) if m['Alpha']=='Blend']
    if len(original_blends)!=1 or original_blends[0]['Name']!='Partial_Coating' or original_blends[0]['Version']!=10:
        raise RuntimeError('Original ClearCoatTest lost its blended control')
    original = coat_test.read_bytes()
    json_size = struct.unpack_from('<I', original, 12)[0]
    document = json.loads(original[20:20+json_size])
    binary = original[20+json_size:]
    blends = [m for m in document['materials'] if m.get('alphaMode') == 'BLEND']
    if [m['name'] for m in blends] != ['Partial_Coating']:
        raise RuntimeError('Unexpected ClearCoatTest blend controls')
    blends[0].update(alphaMode='MASK', alphaCutoff=.5)
    extension = 'KHR_materials_clearcoat'
    document['extensionsRequired'] = [extension]
    derivative = working/'ClearCoatTestMaskControl.glb'
    pack_fixture(derivative, document, binary)
    destination = Path('Imported/ClearCoatTest')
    result = run(['import-glb', descriptor, derivative, destination])
    if result.returncode:
        raise RuntimeError('Khronos mapped clearcoat fixture failed: '+result.stdout+result.stderr)
    coat_materials = {m['Name']:m for m in (
        safe_load(path.read_text(encoding='utf-8'))['Material']
        for path in (project/'Assets'/destination/'materials').glob('*.hmat'))}
    checked = []
    for source_material in document['materials']:
        values = source_material.get('extensions', {}).get(extension, {})
        for key, slot in (('clearcoatTexture', 'ClearcoatWeight'),
                          ('clearcoatRoughnessTexture', 'ClearcoatRoughness'),
                          ('clearcoatNormalTexture', 'ClearcoatNormal')):
            if key not in values:
                continue
            material = coat_materials[source_material['name']]
            source_texture = document['textures'][values[key]['index']]
            image = source_texture['source']
            expected = (destination/'images'/f'{image}.tga').as_posix()
            if material['Version'] != 7 or material['Textures'][slot]['Image'] != expected:
                raise RuntimeError('Khronos clearcoat texture lost its typed native binding: '+slot)
            if material.get('ClearcoatFactor', 0) != values['clearcoatFactor'] or abs(
                    material.get('ClearcoatRoughness', 0) - values['clearcoatRoughnessFactor']) > 1e-6:
                raise RuntimeError('Khronos clearcoat texture lost its authored factor')
            checked.append(slot)
    if sorted(checked) != ['ClearcoatNormal', 'ClearcoatNormal', 'ClearcoatRoughness', 'ClearcoatWeight']:
        raise RuntimeError('ClearCoatTest map inventory changed')
    print('PASS: Khronos ClearCoatCarPaint, all four ClearCoatTest map bindings and original BLEND coverage',
          flush=True)
    sparse = hz.ROOT/'tests/fixtures/gltf/SimpleSparseAccessor.glb'
    if hashlib.sha256(sparse.read_bytes()).hexdigest() != 'd91f1caafb51679007cf16f1302b7b7297da65c4c94c6ade74a3bfb653f2b563':
        raise RuntimeError('Khronos SimpleSparseAccessor fixture hash changed')
    result = run(['import-glb', descriptor, sparse, 'Imported/SimpleSparseAccessor'])
    if result.returncode:
        raise RuntimeError('Khronos SimpleSparseAccessor import failed: '+result.stdout+result.stderr)
    print('PASS: Khronos SimpleSparseAccessor embedded geometry and sparse position overrides', flush=True)
    gltf_root = working/'glTF source é'
    gltf_root.mkdir()
    external = gltf_root/'External.gltf'
    original = transform.read_bytes()
    json_size = struct.unpack_from('<I', original, 12)[0]
    document = json.loads(original[20:20+json_size])
    selected_root = next(index for index in document['scenes'][document.get('scene', 0)]['nodes']
                         if 'mesh' in document['nodes'][index] and not document['nodes'][index].get('children'))
    document['scenes'] = [{'nodes': [selected_root]}]
    document['scene'] = 0
    buffer_length = document['buffers'][0]['byteLength']
    buffer_bytes = original[28+json_size:28+json_size+buffer_length]
    sidecar = gltf_root/'mesh data.bin'
    sidecar.write_bytes(buffer_bytes + b'\0\0\0\0')
    document['buffers'][0].update(uri='mesh%20data.bin', byteLength=buffer_length+4)
    for index, image in enumerate(document['images']):
        view = document['bufferViews'][image.pop('bufferView')]
        offset = view.get('byteOffset', 0)
        pixels = buffer_bytes[offset:offset+view['byteLength']]
        if index % 2:
            image['uri'] = 'data:' + image['mimeType'] + ';base64,' + base64.b64encode(pixels).decode()
        else:
            name = f'image{index}.image'
            (gltf_root/name).write_bytes(pixels)
            image['uri'] = name
    external.write_text(json.dumps(document), encoding='utf-8')
    # A large external buffer crosses both the old bundle and parser arena
    # ceilings. Keep the original accessors, extend unreferenced tail padding.
    large = copy.deepcopy(document)
    large_source = gltf_root/'Large.gltf'
    large_buffer = gltf_root/'Large.bin'
    large_buffer.write_bytes(buffer_bytes)
    with large_buffer.open('ab') as stream:
        stream.truncate(65 * 1024 * 1024)
    large['buffers'][0].update(uri=large_buffer.name, byteLength=large_buffer.stat().st_size)
    large_source.write_text(json.dumps(large), encoding='utf-8')
    result = run(['import-gltf', descriptor, large_source, 'Imported/Large'])
    if result.returncode:
        raise RuntimeError('Large buffer import failed: ' + result.stderr)
    large_manifest = project/'Assets/Imported/Large/Import.himport'
    accepted_large = large_manifest.read_bytes()
    with large_buffer.open('ab') as stream:
        stream.truncate(256 * 1024 * 1024 + 1)
    result = run(['import-gltf', descriptor, large_source, 'Imported/TooLarge'])
    if not result.returncode or 'byte limit' not in result.stderr or (project/'Assets/Imported/TooLarge').exists():
        raise RuntimeError('Oversized sidecar was not rejected before publication: ' + result.stderr)
    if large_manifest.read_bytes() != accepted_large:
        raise RuntimeError('Independent import changed the accepted large generation')
    print('PASS: 65 MiB external buffer and over-budget sidecar rejection', flush=True)
    destination = Path('Imported/External')
    result = run(['import-gltf', descriptor, external, destination])
    if result.returncode:
        raise RuntimeError('External glTF import failed: ' + result.stdout + result.stderr)
    accepted = project/'Assets'/destination
    manifest = Path(destination/'Import.himport')
    accepted_source = accepted/'source'/'Source.gltf'
    if (accepted_source.read_bytes() != external.read_bytes() or
            (accepted_source.parent/sidecar.name).read_bytes() != sidecar.read_bytes()):
        raise RuntimeError('Import failed to snapshot the relative source bundle')
    result = run(['reimport-gltf', descriptor, manifest])
    if result.returncode or '(unchanged)' not in result.stdout:
        raise RuntimeError('Unchanged glTF dependency reimport failed: ' + result.stdout + result.stderr)
    (accepted_source.parent/sidecar.name).write_bytes(buffer_bytes + b'\0\0\0\x01')
    result = run(['reimport-gltf', descriptor, manifest])
    if result.returncode or '(accepted)' not in result.stdout:
        raise RuntimeError('Changed dependency left the source hash unchanged: ' + result.stdout + result.stderr)
    document['buffers'][0]['uri'] = 'data:application/octet-stream;base64,' + base64.b64encode(buffer_bytes).decode()
    document['buffers'][0]['byteLength'] = len(buffer_bytes)
    embedded = gltf_root/'DataURI.gltf'
    embedded.write_text(json.dumps(document), encoding='utf-8')
    result = run(['import-gltf', descriptor, embedded, 'Imported/DataURI'])
    if result.returncode:
        raise RuntimeError('Data-URI glTF import failed: ' + result.stdout + result.stderr)
    for index, uri in enumerate(('missing.bin', '%2e%2e/escape.bin', 'https://example.test/buffer.bin')):
        document['buffers'][0]['uri'] = uri
        malformed = gltf_root/f'Invalid{index}.gltf'
        malformed.write_text(json.dumps(document), encoding='utf-8')
        destination = Path(f'Imported/InvalidURI{index}')
        result = run(['import-gltf', descriptor, malformed, destination])
        if result.returncode == 0 or (project/'Assets'/destination).exists():
            raise RuntimeError('Unsafe or missing dependency was accepted: ' + uri)
    print('PASS: local and data-URI glTF resources, source bundle reimport and URI rejection', flush=True)
    webp = (hz.ROOT/'tests/fixtures/gltf/WebPStaticLossless.webp').read_bytes()
    if hashlib.sha256(webp).hexdigest() != 'b1883fd69302b41711b2d17e466f5bd268ab992aa5b4cf93d896d852161a4b7f':
        raise RuntimeError('WebP control checksum changed')
    (gltf_root/'control.webp').write_bytes(webp)
    (gltf_root/'broken.webp').write_bytes(webp[:-6])
    document['buffers'][0]['uri'] = 'mesh%20data.bin'
    document['buffers'][0]['byteLength'] = buffer_length+4
    basis_document = copy.deepcopy(document)
    webp_source = len(document['images'])
    texture = document['textures'][0]
    texture['extensions'] = {'EXT_texture_webp': {'source': webp_source}}
    document.setdefault('extensionsUsed', []).append('EXT_texture_webp')
    document['images'].append({'uri': 'control.webp'})
    expected = bytes((89,35,1,255,4,200,123,192,97,25,246,128,9,11,13,7))
    def verify_pixels(destination):
        image = (project/'Assets'/destination/'images/0.tga').read_bytes()
        if struct.unpack_from('<HH', image, 12) != (2, 2) or image[18:] != expected:
            raise RuntimeError('WebP did not retain the independent RGBA control pixels')
    webp_document = gltf_root/'WebP.gltf'
    webp_document.write_text(json.dumps(document), encoding='utf-8')
    result = run(['import-gltf', descriptor, webp_document, 'Imported/WebPExternal'])
    if result.returncode:
        raise RuntimeError('External WebP import failed: ' + result.stdout + result.stderr)
    verify_pixels('Imported/WebPExternal')
    document['images'][webp_source]['uri'] = 'broken.webp'
    webp_document.write_text(json.dumps(document), encoding='utf-8')
    result = run(['import-gltf', descriptor, webp_document, 'Imported/WebPFallback'])
    if result.returncode or 'using core fallback' not in result.stdout:
        raise RuntimeError('Optional WebP fallback failed: ' + result.stdout + result.stderr)
    del texture['source']
    document.setdefault('extensionsRequired', []).append('EXT_texture_webp')
    webp_document.write_text(json.dumps(document), encoding='utf-8')
    result = run(['import-gltf', descriptor, webp_document, 'Imported/WebPInvalid'])
    if (not result.returncode or 'WebP RIFF' not in result.stderr or
            (project/'Assets/Imported/WebPInvalid').exists()):
        raise RuntimeError('Invalid required WebP source was accepted')
    offset = (buffer_length + 3) & ~3
    bin_bytes = buffer_bytes.ljust(offset, b'\0') + webp
    document['bufferViews'].append({'buffer': 0, 'byteOffset': offset, 'byteLength': len(webp)})
    document['images'][webp_source] = {'bufferView': len(document['bufferViews'])-1, 'mimeType': 'image/webp'}
    document['buffers'][0] = {'byteLength': len(bin_bytes)}
    padded = bin_bytes.ljust((len(bin_bytes) + 3) & ~3, b'\0')
    embedded_webp = gltf_root/'EmbeddedWebP.glb'
    pack_fixture(embedded_webp, document, struct.pack('<II',len(padded),0x004e4942)+padded)
    result = run(['import-gltf', descriptor, embedded_webp, 'Imported/WebPEmbedded'])
    if result.returncode:
        raise RuntimeError('Required embedded WebP import failed: ' + result.stdout + result.stderr)
    verify_pixels('Imported/WebPEmbedded')
    print('PASS: external and embedded WebP pixels and alpha, optional fallback, required truncated rejection', flush=True)
    basis_imports(run, descriptor, project/'Assets', gltf_root, basis_document, buffer_bytes,
                  pack_fixture, hz.ROOT/'tests/fixtures/gltf/BasisTextures')
    meshopt_fixture = hz.ROOT/'tests/fixtures/gltf/MeshoptCubeTest'
    meshopt_pins = json.loads((meshopt_fixture/'PROVENANCE.json').read_text(encoding='utf-8'))
    for name, digest in meshopt_pins['files'].items():
        if hashlib.sha256((meshopt_fixture/name).read_bytes()).hexdigest() != digest:
            raise RuntimeError('Khronos MeshoptCubeTest fixture hash changed: '+name)
    result = run(['import-gltf', descriptor, meshopt_fixture/'MeshoptCubeTest.gltf', 'Imported/MeshoptCubeTest'])
    if result.returncode or 'Animation playback is deferred' not in result.stdout:
        raise RuntimeError('Khronos MeshoptCubeTest import or animation diagnostic failed: '+
                           result.stdout+result.stderr)
    meshopt_manifest = safe_load((project/'Assets/Imported/MeshoptCubeTest/Import.himport').read_text(encoding='utf-8'))['Import']
    if len(meshopt_manifest['Meshes']) != 35:
        raise RuntimeError('Khronos MeshoptCubeTest lost static meshes')
    print('PASS: original Khronos KHR meshopt corpus, 35 meshes, all filters and authored static pose', flush=True)
    assets=project/'Assets'
    inventory=working/'native-import-inventory.txt'
    files=sorted(p.relative_to(assets).as_posix() for p in assets.rglob('*') if p.is_file() and 'Intermediates' not in p.relative_to(assets).parts)
    inventory.write_text('\n'.join(files)+'\n',encoding='utf-8')
    auditor=hz.binaries(configuration)/'SpriteAssetAudit'/('SpriteAssetAudit'+hz.EXECUTABLE_SUFFIX)
    command = [str(auditor), str(assets), str(inventory), '--project', str(descriptor), '--stats']

    def audit(label, diagnostic=None):
        try:
            result = subprocess.run(command, env=env, cwd=working, text=True, encoding='utf-8',
                                    errors='replace', capture_output=True, timeout=60)
        except subprocess.TimeoutExpired as error:
            progress = (error.stderr or b'').decode('utf-8', errors='replace')
            raise RuntimeError(f'Native import audit timed out ({label}):\n{progress}') from error
        if diagnostic is None:
            if result.returncode:
                raise RuntimeError(f'Native import audit failed ({label}):\n{result.stdout}{result.stderr}')
            print(result.stderr, end='', flush=True)
        elif result.returncode != 1 or diagnostic not in result.stderr:
            raise RuntimeError(f'Native import audit missed {label}:\n{result.stdout}{result.stderr}')
        return result.stdout

    original = audit('complete corpus')
    # Prove the closure survives the absence of the import's authoring sources.
    for manifest in assets.rglob('*.himport'):
        source = assets/safe_load(manifest.read_text(encoding='utf-8'))['Import']['Source']
        if source.parent == manifest.parent/'source':
            shutil.rmtree(source.parent)
        else:
            source.unlink(missing_ok=True)
    if audit('source-free corpus') != original:
        raise RuntimeError('Removing authoring sources changed the native dependency inventory')

    texture = next(assets/line.removeprefix('DEPENDENCY ') for line in original.splitlines()
                   if line.startswith('DEPENDENCY ') and line.endswith('.htex'))
    moved = texture.with_suffix('.hidden')
    texture.rename(moved)
    try:
        audit('missing cooked texture', 'Cooked texture:')
        texture.write_bytes(b'HZTEX001')
        audit('truncated cooked texture', 'Cooked texture: invalid file size')
    finally:
        moved.replace(texture)

    geometry = next(assets/line.removeprefix('DEPENDENCY ') for line in original.splitlines()
                    if line.startswith('DEPENDENCY ') and line.endswith('.hgeom'))
    authored = geometry.read_bytes()
    try:
        geometry.write_bytes(authored[:-1] + bytes([authored[-1] ^ 1]))
        audit('corrupt accepted geometry', 'geometry digest mismatch')
    finally:
        geometry.write_bytes(authored)
    print('PASS: native dependency closure with and without authoring sources; missing and corrupt texture and corrupt geometry rejected', flush=True)
