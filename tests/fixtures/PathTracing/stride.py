"""Prepare isolated Stride Gallery population projects for native host comparisons."""
import argparse
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess

SOURCE = Path(__file__).resolve().parents[3] / 'examples/RenderingReference'


def prepare(out):
    out.mkdir(parents=True, exist_ok=False)
    assets = out / 'Assets'
    scenes = assets / 'Scenes'
    scenes.mkdir(parents=True)
    for folder in ('Native/Direct_v1', 'Reference/Cornell_v1', 'Reference/Optics_v1',
                   'Reference/Kinetic_v1', 'Reference/Stride_v1'):
        shutil.copytree(SOURCE / 'Assets' / folder, assets / folder)
    for filename in ('Sphere.himport', 'Sphere.hmesh', 'Sphere.hprefab', 'Neutral.hmat',
                     'Source.generated', 'geometry/Sphere.hgeom'):
        rel = Path('Reference/Direct_v1') / filename
        (assets / rel).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(SOURCE / 'Assets' / rel, assets / rel)

    project = (SOURCE / 'RenderingReference-Stride.hproj').read_text()
    stage = (SOURCE / 'Assets/Scenes/Stride_v1.hazel').read_text()
    graphs = assets / 'Reference/Stride_v1'
    animation = json.loads((graphs / 'Interval.hskgraph').read_text())
    before, actor = stage.split('  - Entity: 102\n')
    template = actor.split('  - Entity: 103\n')[0]
    first = int(re.search(r'Parent: 0, Order: (\d+)', template)[1])
    for count, shared in [(2, False), (8, False), (24, False), (24, True)]:
        name = f'Stride{count}' + ('Shared' if shared else '')
        scene = before
        for i in range(count - 1):
            variant = 'Interval'
            if i and not shared:
                variant = f'Runner{i}'
                graph = dict(animation, ID=variant)
                graph['Motions'] = [dict(m, Rate=m['Rate'] + .013 * i) for m in animation['Motions']]
                (graphs / f'{variant}.hskgraph').write_text(json.dumps(graph))
            entry = template.replace(f'Order: {first}', f'Order: {first+i}')
            if count > 2:
                pos = [.65 + .32 * (i % 4), .275, .5 - .21 * (i // 4)]
                entry = re.sub('Translation: .*', f'Translation: {pos}', entry)
                entry = re.sub('Scale: .*', 'Scale: [0.28, 0.28, 0.28]', entry)
            scene += f'  - Entity: {102+i}\n' + entry.replace('Interval', variant)
        if count == 2:
            scene = stage
        (scenes / f'{name}.hazel').write_text(scene)
        (out / f'{name}.hproj').write_text(project.replace('Stride_v1.hazel', name + '.hazel'))


def reimport(original):
    """Widen the bind mesh in a separate copy. Retain the same rig and clip IDs."""
    project = original.with_name('changed')
    shutil.copytree(original, project)
    src = project / 'Assets/Reference/Stride_v1/Rig/source'
    doc = json.loads((src / 'Source.gltf').read_text())
    data = bytearray((src / 'Stride.bin').read_bytes())
    for part in doc['meshes'][0]['primitives']:
        a = doc['accessors'][part['attributes']['POSITION']]
        start = doc['bufferViews'][a['bufferView']]['byteOffset']
        for i in range(a['count']):
            x, = struct.unpack_from('<f', data, start + i * 12)
            struct.pack_into('<f', data, start + i * 12, 1.04 * x)
        for name in ['min', 'max']:
            a[name][0] *= 1.04
    (src / 'Stride.bin').write_bytes(data)
    (src / 'Source.gltf').write_text(json.dumps(doc, separators=(',', ':')))
    subprocess.run(['bin/Release-macos-arm64/HazelProject/HazelProject', 'reimport-gltf',
                    project / 'Stride2.hproj', 'Reference/Stride_v1/Rig/Import.himport'], check=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path, help='New directory for the four isolated projects')
    parser.add_argument('--reimport', action='store_true')
    args = parser.parse_args()
    prepare(args.out)
    if args.reimport:
        reimport(args.out.resolve())
