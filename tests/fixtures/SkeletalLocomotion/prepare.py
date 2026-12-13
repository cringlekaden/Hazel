#!/usr/bin/env python3
"""Select the pinned source takes or assemble the native two-actor test scene."""
import json
import re
import shutil
import struct
import sys
from pathlib import Path

CLIP_NAMES = ('Idle_Loop', 'Walk_Loop', 'Jog_Fwd_Loop')


def trim(source):
    doc = json.loads(source.read_text())
    clips = {clip['name']: clip for clip in doc['animations']}
    doc['animations'] = [clips[name] for name in CLIP_NAMES]
    source.with_name('Locomotion.gltf').write_text(json.dumps(doc, separators=(',', ':')))
    rest = dict(doc)
    del rest['animations']
    source.with_name('RestRig.gltf').write_text(json.dumps(rest, separators=(',', ':')))
    for key in ('meshes', 'skins', 'materials'):
        doc.pop(key, None)
    for node in doc['nodes']:
        node.pop('mesh', None)
        node.pop('skin', None)
    source.with_name('Takes.gltf').write_text(json.dumps(doc, separators=(',', ':')))
    doc['animations'] = [clips['Jog_Fwd_Loop']]
    source.with_name('Run.gltf').write_text(json.dumps(doc, separators=(',', ':')))


def clips(project, source):
    assets = project / 'Assets'
    folder = assets / source
    manifest = (folder / 'Import.himport').read_text()
    mesh = re.search(r'Output: (\S+\.hmesh)', manifest)[1]
    geometry = re.search(r'Geometry: (\S+\.hgeom)', manifest)[1]
    data = (assets / geometry).read_bytes()
    primitives, = struct.unpack_from('<Q', data, 40)
    primitive_count, = struct.unpack_from('<I', data, 56)
    native = data[primitives + primitive_count * 48:]
    return mesh, clip_ids(native)


def clip_ids(native):
    if native[:8] not in (b'HZSLIB01', b'HZSLIB02'):
        from hashlib import sha256
        name_size, = struct.unpack_from('<I', native, 28)
        return {native[32:32+name_size].decode(): sha256(native).hexdigest()}
    count, = struct.unpack_from('<I', native, 8)
    offset = 12
    result = {}
    for _ in range(count):
        identity = native[offset:offset+32].hex()
        offset += 64 if native[:8] == b'HZSLIB02' else 32
        size, = struct.unpack_from('<I', native, offset)
        offset += 4
        clip = native[offset:offset+size]
        name_size, = struct.unpack_from('<I', clip, 28)
        result[clip[32:32+name_size].decode()] = identity
        offset += size
    return result


def read_standalone(path):
    library = path.read_bytes()
    if library[:8] != b'HZCLIP01' or library[72:80] not in (b'HZSLIB01', b'HZSLIB02'):
        raise ValueError('Unexpected standalone clip envelope')
    return clip_ids(library[72:])


def assemble(project):
    assets = project / 'Assets'
    _, embedded = clips(project, 'Characters/Locomotion')
    if (assets / 'Takes.hclips').exists():
        clip_source = 'Takes.hclips'
        external = read_standalone(assets / clip_source)
        sources = [(clip_source, external)] * 3
    else:
        run_mesh = 'Run.hclips'
        if (assets / run_mesh).exists():
            external = read_standalone(assets / run_mesh)
        else:
            run_mesh, external = clips(project, 'Characters/Run')
        sources = [('', embedded), ('', embedded), (run_mesh, external)]
    graph = {'Version': 1, 'Entry': 0, 'Speed': 0, 'States': [], 'Transitions': []}
    for label, source_name, (clip_source, states) in zip(('Idle', 'Walk', 'Run'), CLIP_NAMES, sources):
        state = dict(Name=label, Clip=states[source_name], Rate=1, Start=0, Loop=True)
        if clip_source:
            state['ClipMesh'] = clip_source
        graph['States'].append(state)
    for src, dst, priority, at_least, threshold in (
            (0, 1, 0, True, .2), (1, 0, 0, False, .2), (1, 2, 1, True, 2.), (2, 1, 0, False, 2.)):
        graph['Transitions'].append(dict(From=src, To=dst, Priority=priority, AtLeast=at_least,
                                         Threshold=threshold, Fade=.25))
    (assets / 'Locomotion.hskgraph').write_text(json.dumps(graph, indent=2))
    prefab = (assets / 'Characters/Locomotion/Model.hprefab').read_text().split('Entities:\n', 1)[1]
    scene = (assets / 'Gallery.hazel').read_text().split('- Entity: 3', 1)[0]
    scene = scene.replace('Authored Texture Compression', 'Skeletal Locomotion')
    scene = scene.replace('    - 10\n    Rotation:', '    - 5\n    Rotation:', 1)
    scene = scene.replace('    - 0\n    - 0\n    - 5', '    - 0\n    - 1\n    - 5', 1)
    for index, (x, driver) in enumerate(((-.8, 'FirstCharacter'), (.8, 'SecondCharacter'))):
        text = prefab
        for ordinal, uuid in enumerate(re.findall(r' Entity: ([0-9]+)', prefab)):
            text = re.sub(rf'(?<=: ){uuid}(?=\n)', str(100+index*100+ordinal), text)
        text = text.replace('Order: 0\n', f'Order: {2+index}\n', 1)
        text = text.replace('Translation: [0, 0, 0]', f'Translation: [{x}, 0, 0]', 1)
        pattern = r'(    MeshRendererComponent:\n      Version: 1\n      Mesh: [^\n]+\n)'
        text = re.sub(pattern, r'    ScriptComponent:\n      ClassName: SkeletalLocomotion.' + driver
                      + r'\n\1      SkeletalGraph: Locomotion.hskgraph\n', text)
        scene += '\n'.join(line[2:] for line in text.splitlines()) + '\n'
    (assets / 'Locomotion.hazel').write_text(scene)
    (project / 'Locomotion.hproj').write_text((project / 'TextureCompression.hproj').read_text()
        .replace('Gallery.hazel', 'Locomotion.hazel').replace('TextureCompression', 'Locomotion')
        .replace('Authored Texture Compression', 'Skeletal Locomotion'))
    scripts = assets / 'Scripts/Source'
    scripts.mkdir(parents=True, exist_ok=True)
    shutil.copy2(Path(__file__).with_name('Locomotion.cs'), scripts / 'Locomotion.cs')
    premake = Path('Hazel/Resources/Templates/HazelScripts.csproj').read_text()
    (scripts.parent / 'HazelScripts.csproj').write_text(premake.replace('@IDENTIFIER@', 'Locomotion'))


if __name__ == '__main__':
    if sys.argv[1] == 'trim':
        trim(Path(sys.argv[2]))
    elif sys.argv[1] == 'assemble':
        assemble(Path(sys.argv[2]))
