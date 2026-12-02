"""Create the cooked texture demonstration with the existing native importer."""
import argparse
import binascii
import json
from pathlib import Path
import shutil
import struct
import subprocess
import zlib

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = ROOT/'tests/fixtures/gltf/BasisTextures'


def png(path, rgba):
    def chunk(kind, content):
        return (struct.pack('>I', len(content)) + kind + content +
                struct.pack('>I', binascii.crc32(kind + content)))
    data = b'\x89PNG\r\n\x1a\n'
    data += chunk(b'IHDR', struct.pack('>2I5B', 16, 8, 8, 6, 0, 0, 0))
    data += chunk(b'IDAT', zlib.compress((b'\0' + bytes(rgba) * 16) * 8))
    path.write_bytes(data + chunk(b'IEND', b''))


def node(identity, tag, position, scale, components):
    return f"""  - Entity: {identity}
    Relationship: {{Parent: 0, Order: {identity-1}}}
    TagComponent: {{Tag: {tag}}}
    TransformComponent:
      Translation: {position}
      Rotation: [0, 0, 0]
      Scale: {scale}
{components}"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--importer', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    project = args.output.resolve()
    project.mkdir(parents=True)
    sources = project/'FixtureSources'
    sources.mkdir()
    assets = project/'Assets'
    assets.mkdir()
    descriptor = project/'TextureCompression.hproj'
    descriptor.write_text("""Project:
  Version: 1
  Name: Authored Texture Compression
  ScriptProject: TextureCompression
  StartScene: Gallery.hazel
  AssetDirectory: Assets
  ScriptModulePath: Scripts/TextureCompression.dll
""")
    geometry = struct.pack('<12f8f6H', -1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0,
                           0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 2, 0, 2, 3)
    (sources/'Quad.bin').write_bytes(geometry)
    scene = """SceneVersion: 3
Scene: Authored Texture Compression
Presentation:
  Mode: SceneReferred
  Exposure: 0
  Background: [0.04, 0.035, 0.03, 1]
Entities:
"""
    scene += node(1, 'Gallery camera', [0, 0, 10], [1, 1, 1], """    CameraComponent:
      Primary: true
      FixedAspectRatio: false
      Camera:
        ProjectionType: 0
        PerspectiveFOV: 0.55
        PerspectiveNear: 0.1
        PerspectiveFar: 100
        OrthographicSize: 10
        OrthographicNear: 0.1
        OrthographicFar: 100
""")
    scene += node(2, 'Key light', [0, 0, 0], [1, 1, 1], """    DirectionalLightComponent:
      Color: [1, 1, 1]
      Intensity: 3
      Enabled: true
""")
    for row, name in enumerate(('ColorAlpha', 'Clearcoat')):
        for column, compressed in enumerate((True, False)):
            label = name + ('Basis' if compressed else 'PNG')
            blend = row == 0
            document = {
                'asset': {'version': '2.0', 'generator': 'Hazel texture qualification'},
                'extensionsUsed': ['KHR_materials_unlit' if blend else 'KHR_materials_clearcoat'],
                'buffers': [{'uri': 'Quad.bin', 'byteLength': len(geometry)}],
                'bufferViews': [
                    {'buffer': 0, 'byteOffset': start, 'byteLength': length, 'target': target}
                    for start, length, target in ((0, 48, 34962), (48, 32, 34962), (80, 12, 34963))
                ],
                'accessors': [
                    {'bufferView': 0, 'componentType': 5126, 'count': 4, 'type': 'VEC3',
                     'min': [-1, -1, 0], 'max': [1, 1, 0]},
                    {'bufferView': 1, 'componentType': 5126, 'count': 4, 'type': 'VEC2'},
                    {'bufferView': 2, 'componentType': 5123, 'count': 6, 'type': 'SCALAR'},
                ],
                'images': [], 'textures': [], 'materials': [],
                'samplers': [{'minFilter': 9984, 'magFilter': 9728}],
                'meshes': [{'primitives': [
                    {'attributes': {'POSITION': 0, 'TEXCOORD_0': 1}, 'indices': 2, 'material': 0}
                ]}],
                'nodes': [{'mesh': 0}], 'scenes': [{'nodes': [0]}], 'scene': 0,
            }
            if compressed:
                document['extensionsUsed'].append('KHR_texture_basisu')
                document['extensionsRequired'] = ['KHR_texture_basisu']

            def texture(name, pixels, fixture):
                index = len(document['textures'])
                if compressed:
                    shutil.copyfile(FIXTURES/fixture, sources/(name+'.ktx2'))
                    document['images'].append({'uri': name+'.ktx2'})
                    document['textures'].append({'sampler': 0, 'extensions': {
                        'KHR_texture_basisu': {'source': index}}})
                else:
                    png(sources/(name+'.png'), pixels)
                    document['images'].append({'uri': name+'.png'})
                    document['textures'].append({'sampler': 0, 'source': index})
                return {'index': index}

            color = texture('Color', [40, 200, 70, 64], 'ETC1S-RGBA.ktx2')
            material = {'name': label, 'pbrMetallicRoughness': {'baseColorTexture': color},
                        'alphaMode': 'BLEND' if blend else 'OPAQUE'}
            if blend:
                material['extensions'] = {'KHR_materials_unlit': {}}
            else:
                packed = texture('Packed', [40, 200, 70, 255], 'UASTC-Zstandard-RGB.ktx2')
                material['pbrMetallicRoughness']['metallicRoughnessTexture'] = packed
                material['occlusionTexture'] = packed
                normal = texture('Normal', [40, 200, 70, 64], 'UASTC-Zstandard-RGBA.ktx2')
                material['normalTexture'] = {**normal, 'scale': .2}
                material['extensions'] = {'KHR_materials_clearcoat': {
                    'clearcoatFactor': .6, 'clearcoatTexture': packed, 'clearcoatRoughnessFactor': .8,
                    'clearcoatRoughnessTexture': packed, 'clearcoatNormalTexture': {**normal, 'scale': .25}}}
            document['materials'].append(material)
            source = sources/(label+'.gltf')
            source.write_text(json.dumps(document, indent=2)+'\n')
            subprocess.run([str(args.importer.resolve()), 'import-gltf', str(descriptor), str(source), label],
                           check=True)
            mesh = next((assets/label/'meshes').glob('*.hmesh')).relative_to(assets).as_posix()
            for index, size in enumerate((1., .45, .17, .05, .016)):
                x = (-2.7 if column == 0 else .5) + (0 if not index else 1 + index * .33)
                y = 1.2 - row * 2.4
                identity = 3 + 10 * row + 5 * column + index
                scene += node(identity, label + f' size {size}', [x, y, 0],
                              [size, size, 1], f"""    MeshRendererComponent:
      Version: 1
      Mesh: {mesh}
      Materials: []
""")
    (assets/'Gallery.hazel').write_text(scene)
    print(descriptor)


if __name__ == '__main__':
    main()
