"""Maintained native CLI fixture checks inside the existing sequential runner."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess

import hazel as hz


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
    for name,case in metadata['cases'].items():
        file=source/'Sources'/name
        if hashlib.sha256(file.read_bytes()).hexdigest()!=case['sha256']:raise RuntimeError('Frozen import source changed: '+name)
        destination=Path('Imported')/file.stem
        result=run(['import-glb',descriptor,file,destination])
        # Preserve the Import_v1 input and ledger. The former extra-UV rejection
        # fixture is admitted once the second native channel is available.
        accepted = case['accepted'] or name == 'ExtraUV.glb'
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

    def pack_uv_fixture(path):
        metadata = json.dumps(document,separators=(',',':')).encode()
        metadata += b' ' * (-len(metadata)%4)
        path.write_bytes(struct.pack('<4sIIII',b'glTF',2,20+len(metadata)+len(binary),len(metadata),0x4e4f534a)
                         + metadata + binary)

    mesh_only = working/'MultiUVTestMesh.glb'
    pack_uv_fixture(mesh_only)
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
    pack_uv_fixture(override)
    result = run(['import-glb',descriptor,override,'Imported/RequiredTextureTransform'])
    if result.returncode:
        raise RuntimeError('Required texture transform import failed: '+result.stdout+result.stderr)
    material, = [safe_load(path.read_text(encoding='utf-8'))['Material']
                 for path in (project/'Assets/Imported/RequiredTextureTransform/materials').glob('*.hmat')]
    if material['Textures']['Emissive']['Coordinates'] != {'Set':1,'Offset':[1,0],'Scale':[-1,1],'Rotation':0}:
        raise RuntimeError('Required texture transform lost texCoord override or signed scale')
    print('PASS: Khronos texture transform fixtures, required override and signed scale',flush=True)
    assets=project/'Assets'
    inventory=working/'native-import-inventory.txt'
    files=sorted(p.relative_to(assets).as_posix() for p in assets.rglob('*') if p.is_file() and 'Intermediates' not in p.relative_to(assets).parts)
    inventory.write_text('\n'.join(files)+'\n',encoding='utf-8')
    auditor=hz.binaries(configuration)/'SpriteAssetAudit'/('SpriteAssetAudit'+hz.EXECUTABLE_SUFFIX)
    result=subprocess.run([str(auditor),str(assets),str(inventory),'--project',str(descriptor)],env=env,cwd=working,text=True,encoding='utf-8',capture_output=True,timeout=60)
    if result.returncode:raise RuntimeError('Native import closure failed: '+result.stdout+result.stderr)
    for file in assets.rglob('*.glb'):file.unlink()
    result=subprocess.run([str(auditor),str(assets),str(inventory),'--project',str(descriptor)],env=env,cwd=working,text=True,encoding='utf-8',capture_output=True,timeout=60)
    if result.returncode:raise RuntimeError('Cooked assets required original source/parser: '+result.stdout+result.stderr)
    print('PASS: generated native material/mesh/prefab/artifact closure, including source-free native audit; no script compilation',flush=True)
