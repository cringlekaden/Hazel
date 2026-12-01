#!/usr/bin/env python3
"""Author the Pavilion material annex from the pinned glTF samples and original geometry."""
import argparse
from collections import defaultdict
from copy import deepcopy
import hashlib
import json
from math import cos, radians, sin, sqrt, tau
from pathlib import Path
import struct
import subprocess
import tempfile

import yaml

from author_pavilion import ASSETS, PROJECT, Architecture, orient, vector, write


SAMPLES = 'MaterialAnnex'
PAINT_HASH = '4d4b32f2ef6d341191f6b6d6834f2b192762c878cd25d44e6b4b14514cd4be93'
WICKER_HASH = 'f162b0cd7f8e6b7cef211eec57762165a78039676b8592ce1f965e2ddb34e843'
COAT_TEST_HASH = 'c3a1cbe318cd043b937130af4eb83ec2ea0b03613387b1b7d769dfab4ac15948'


def load(path):
    return yaml.safe_load(path.read_text(encoding='utf-8'))


def import_model(importer, source, name):
    project = PROJECT / 'RenderingShowcase-Annex.hproj'
    imported = ASSETS / SAMPLES / name
    if not imported.exists():
        subprocess.run([importer, 'import-glb', project, source, f'{SAMPLES}/{name}'], check=True)
    elif source.read_bytes() != (imported / 'Source.glb').read_bytes():
        raise ValueError(f'{name} source changed. Reimport the authored GLB before composing the scene.')
    return load(imported / 'Model.hprefab')['Entities']


def material(name, rgb, roughness, metalness=0, emission=(0, 0, 0), gain=1):
    texture = dict(Image='', Min='LinearMipmapLinear', Mag='Linear', S='Repeat', T='Repeat')
    result = dict(Version=1, Name=name, Model='MetallicRoughness', BaseColor=vector((*rgb, 1)),
                  Emissive=vector(emission), Metallic=metalness, Roughness=roughness, NormalScale=1,
                  OcclusionStrength=1, Alpha='Opaque', AlphaCutoff=.5, DoubleSided=False,
                  Textures={slot: texture.copy() for slot in ('BaseColor', 'MetallicRoughness',
                                                             'Normal', 'Occlusion', 'Emissive')})
    if gain != 1:
        result['EmissiveStrength'] = gain
    return result


def airfoil(architecture):
    position, normal, uv, indices = architecture.parts['Swept airfoil coupon', 'Coated paint']
    span, circumference = 32, 64
    for i in range(span + 1):
        u = i / span
        width, depth = .14 - .078*u, .53 - .28*u
        for j in range(circumference + 1):
            v = j / circumference
            c, s = cos(v*tau), sin(v*tau)
            position.append((2.55*u - 1.275, .20*u + width*c, .70*u + depth*s - .35))
            along = (2.55, .20 - .078*c, .70 - .28*s)
            around = (0, -width*s, depth*c)
            n = tuple(around[(k+1)%3]*along[(k+2)%3] - around[(k+2)%3]*along[(k+1)%3]
                      for k in range(3))
            length = sqrt(sum(x*x for x in n))
            normal.append(tuple(x/length for x in n))
            uv.append((u, v))
            if i and j:
                end = len(position) - 1
                across = end - circumference - 1
                indices.extend((across-1, across, end, across-1, end, end-1))
    position, normal, uv, indices = architecture.parts['Airfoil end caps', 'Edge trim']
    for u, direction in ((0, -1), (1, 1)):
        center = len(position)
        origin = (2.55*u - 1.275, .20*u, .70*u - .35)
        position.append(origin)
        normal.append((direction, 0, 0))
        uv.append((.5, .5))
        for j in range(circumference):
            v = j / circumference
            c, s = cos(v*tau), sin(v*tau)
            position.append((origin[0], origin[1] + (.14 - .078*u)*c,
                             origin[2] + (.53 - .28*u)*s))
            normal.append((direction, 0, 0))
            uv.append((.5+.5*c, .5+.5*s))
        for j in range(circumference):
            a, b = center+1+j, center+1+(j+1)%circumference
            indices.extend((center, a, b) if direction > 0 else (center, b, a))


def compose(importer, paint_source, wicker_source):
    projection = dict(ProjectionType=0, PerspectiveFOV=radians(43), PerspectiveNear=.05,
                      PerspectiveFar=100, OrthographicSize=8, OrthographicNear=.1, OrthographicFar=100)
    descriptor = load(PROJECT / 'RenderingShowcase-Studio.hproj')
    descriptor['Project'].update(Name='The Pavilion | Materials Annex', StartScene='Scenes/MaterialAnnex.hazel')
    write(PROJECT / 'RenderingShowcase-Annex.hproj', descriptor)
    paint, = [e for e in import_model(importer, paint_source, 'ClearCoatCarPaint') if 'MeshRendererComponent' in e]
    wicker, = [e for e in import_model(importer, wicker_source, 'ClearcoatWicker') if 'MeshRendererComponent' in e]

    stage = Architecture()
    stage.box(('Honed basalt floor', 'Basalt'), (0, -.16, 0), (18, .28, 14))
    stage.box(('Teal exhibition wall', 'Wall'), (0, 1.8, -2.85), (9.6, 3.6, .32))
    stage.box(('Brass wall lettering rail', 'Edge trim'), (0, 2.65, -2.67), (8.8, .023, .024))
    stage.box(('Backlit reveal', 'Opal'), (0, 2.68, -2.655), (8.8, .023, .015))
    for x, z, width in ((-1.9, 1.14, 3.25), (-1.9, -.90, 3.25), (2.15, -.45, 1.42), (3.66, -.62, 1.15)):
        stage.box(('Basalt plinths', 'Basalt'), (x, .42, z), (width, .84, 1.42))
        stage.box(('Pedestal caps', 'Wall'), (x, .855, z), (width+.06, .03, 1.48))
        stage.box(('Brass inset', 'Edge trim'), (x, .77, z+.717), (width-.16, .024, .015))
    airfoil(stage)
    with tempfile.TemporaryDirectory(prefix='hazel-material-annex-') as tmp:
        source = Path(tmp) / 'MaterialAnnex.glb'
        stage.glb(source)
        fixtures = [e for e in import_model(importer, source, 'Architecture') if 'MeshRendererComponent' in e]

    root = ASSETS / SAMPLES
    paint_material = load(ASSETS / SAMPLES / 'ClearCoatCarPaint/Import.himport')['Import']['Materials'][0]['Output']
    base_paint = load(ASSETS / paint_material)['Material']
    base_paint.pop('ClearcoatFactor')
    base_paint.pop('ClearcoatRoughness', None)
    base_paint.update(Name='Uncoated flake paint', Version=3)
    variants = {
        'Uncoated paint': base_paint,
        'Basalt': material('Honed basalt', (.075, .088, .099), .66),
        'Wall': material('Annex wall enamel', (.028, .070, .075), .57),
        'Edge trim': material('Satin brass trim', (.46, .29, .12), .31, .92),
        'Opal': material('Warm opal diffuser', (.32, .21, .12), .38, emission=(1,.68,.41), gain=3),
    }
    material_paths = {'Coated paint': paint_material}
    for key, properties in variants.items():
        path = Path(SAMPLES) / f'{key}.hmat'
        write(ASSETS / path, {'Material': properties})
        material_paths[key] = path.as_posix()

    objects = []
    order = defaultdict(int)

    def entity(tag, position=(0, 0, 0), rotation=(0, 0, 0), scale=(1, 1, 1), parent=0, **components):
        ident = len(objects) + 1
        objects.append(dict(Entity=ident, Relationship=dict(Parent=parent, Order=order[parent]),
                            TagComponent=dict(Tag=tag), TransformComponent=dict(
                                Translation=vector(position), Rotation=vector(rotation), Scale=vector(scale)),
                            **components))
        order[parent] += 1

    for tag, eye, at, primary in (
        ('01 Annex overview', (5.15, 3.2, 8.5), (.1, 1.2, -.35), True),
        ('02 Airfoil finish comparison', (-.35, 2.7, 5.1), (-1.9, .85, .1), False),
        ('03 Wicker coating close-up', (3.68, 2.04, 2.35), (2.15, 1.30, -.44), False),
    ):
        entity(tag, eye, orient(eye, at),
               CameraComponent=dict(Camera=projection.copy(), Primary=primary, FixedAspectRatio=False))
    entity('Soft directional key', rotation=orient((3, 6, 5), (0, 0, 0)),
           DirectionalLightComponent=dict(Enabled=True, Color=vector((1,.89,.77)), Intensity=2.4))
    entity('Cool raking projector', (-1, 3.3, -1.9), orient((-1, 3.3, -1.9), (-1.7, .8, .5)),
           SpotLightComponent=dict(Enabled=True, Color=vector((.60,.79,1)), Intensity=35, Range=8,
                                   InnerCone=.28, OuterCone=.53, CastShadows=True, ShadowResolution=512))
    for fixture in fixtures:
        label, finish = fixture['TagComponent']['Tag'].split(' / ')
        mesh = fixture['MeshRendererComponent']
        slot, = load(ASSETS / mesh['Mesh'])['Mesh']['Slots']
        instances = ((label, (0, 0, 0), finish),)
        if label in ('Swept airfoil coupon', 'Airfoil end caps'):
            instances = ((f'{label} | coated', (-1.9,.99,-.90), finish),
                         (f'{label} | uncoated', (-1.9,.99,1.14),
                          'Uncoated paint' if finish == 'Coated paint' else finish))
        for name, position, material_key in instances:
            instance = deepcopy(mesh)
            instance['Materials'] = [{'Slot': slot['ID'], 'Material': material_paths[material_key]}]
            entity(name, position, MeshRendererComponent=instance)
    entity('Khronos Clearcoat Wicker', (2.15,1.36,-.45),
           MeshRendererComponent=wicker['MeshRendererComponent'])
    entity('Khronos Clear Coat Car Paint', (3.66,1.36,-.62),
           MeshRendererComponent=paint['MeshRendererComponent'])
    def label(tag, text, position, size):
        entity(tag, position, scale=(size, size, size),
               TextComponent=dict(TextString=text, FontFamily='', FontStyle=0,
                                  Color=vector((.92,.87,.74,1)), Kerning=.025, LineSpacing=0))

    label('Annex title', 'MATERIALS  /  SURFACE FINISH', (-4.25, 2.88, -2.67), .30)
    label('Uncoated sample caption', 'FLAKE PAINT', (-3.36, .60, 1.853), .15)
    label('Coated sample caption', 'FLAKE PAINT + CLEARCOAT', (-3.36, .60, -.187), .15)
    label('Wicker caption', 'COATED WICKER', (1.54, .60, .263), .13)
    label('Car paint caption', 'CAR PAINT', (3.18, .60, .093), .13)

    write(ASSETS / 'Scenes/MaterialAnnex.hazel',
          dict(SceneVersion=3, Scene='The Pavilion | Materials Annex',
               Presentation=dict(Mode='SceneReferred', Exposure=-.35, TemporalAA=True,
                                 Background=vector((.025,.039,.043,1)),
                                 Environment=dict(Asset='Environments/Studio.henv', Yaw=-.60,
                                                  Gain=.8, Lighting=True, Background=True),
                                 Shadows=dict(Enabled=True, Resolution=1024, Distance=24, SplitLambda=.65,
                                              NormalBias=.2, DepthBias=.05, Blend=.15)),
               Entities=objects))


def compose_diagnostic(importer, test_source):
    original = test_source.read_bytes()
    json_size = struct.unpack_from('<I', original, 12)[0]
    document = json.loads(original[20:20+json_size])
    binary_chunk = original[20+json_size:]
    blend, = [m for m in document['materials'] if m.get('alphaMode') == 'BLEND']
    if blend['name'] != 'Partial_Coating':
        raise ValueError('Expected the Khronos partial-coating blend control')
    blend.update(alphaMode='MASK', alphaCutoff=.5)
    document['extensionsRequired'] = ['KHR_materials_clearcoat']
    metadata = json.dumps(document, separators=(',', ':')).encode()
    metadata += b' ' * (-len(metadata) % 4)
    with tempfile.TemporaryDirectory(prefix='hazel-clearcoat-diagnostic-') as tmp:
        source = Path(tmp) / 'ClearCoatTestMaskControl.glb'
        source.write_bytes(struct.pack('<4sIIII', b'glTF', 2, 20 + len(metadata) + len(binary_chunk),
                                       len(metadata), 0x4e4f534a) + metadata + binary_chunk)
        entities = import_model(importer, source, 'ClearCoatTest')
    entities.append(dict(Entity=1, Relationship=dict(Parent=0, Order=1),
        TagComponent=dict(Tag='01 Clearcoat'),
        TransformComponent=dict(Translation=vector((0,0,14)), Rotation=vector((0,0,0)), Scale=vector((1,1,1))),
        CameraComponent=dict(Camera=dict(ProjectionType=1, PerspectiveFOV=.75, PerspectiveNear=.01,
            PerspectiveFar=100, OrthographicSize=13.8, OrthographicNear=.01, OrthographicFar=100),
            Primary=True, FixedAspectRatio=False)))
    scene_path = 'Scenes/ClearcoatDiagnostic.hazel'
    write(ASSETS / scene_path, dict(SceneVersion=3, Scene='Clearcoat diagnostic',
        Presentation=dict(Mode='SceneReferred', Exposure=0, Background=vector((.035,.035,.035,1)),
            Environment=dict(Asset='Environments/Studio.henv', Yaw=-.6, Gain=1,
                             Lighting=True, Background=False)),
        Entities=entities))
    descriptor = load(PROJECT / 'RenderingShowcase-Annex.hproj')
    descriptor['Project'].update(Name='The Pavilion | Clearcoat Diagnostic', StartScene=scene_path)
    write(PROJECT / 'RenderingShowcase-ClearcoatDiagnostic.hproj', descriptor)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--importer', type=Path, required=True)
    parser.add_argument('--paint', type=Path, required=True)
    parser.add_argument('--wicker', type=Path, required=True)
    parser.add_argument('--clearcoat-test', type=Path,
                        default=PROJECT.parents[1] / 'tests/fixtures/gltf/ClearCoatTest.glb')
    args = parser.parse_args()
    for path, expected in ((args.paint, PAINT_HASH), (args.wicker, WICKER_HASH),
                           (args.clearcoat_test, COAT_TEST_HASH)):
        if hashlib.sha256(path.read_bytes()).hexdigest() != expected:
            parser.error(f'source digest differs for {path}')
    compose(args.importer.resolve(), args.paint.resolve(), args.wicker.resolve())
    compose_diagnostic(args.importer.resolve(), args.clearcoat_test.resolve())


if __name__ == '__main__':
    main()
