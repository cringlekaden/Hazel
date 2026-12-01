#!/usr/bin/env python3
"""Prepare the Carmine configuration of Khronos Car Concept for Hazel."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

SOURCE_SHA256 = 'c272098089d78c5cd9fd9f24ff50ee8acf8d932c55f2d55fc10adb6c8998966b'


def prepare(source):
    data = source.read_bytes()
    if hashlib.sha256(data).hexdigest() != SOURCE_SHA256:
        raise ValueError('Car Concept source differs from the pinned Khronos release')
    length, = struct.unpack_from('<I', data, 12)
    model = json.loads(data[20:20 + length])
    binary = data[28 + length:]

    def view_bytes(index):
        view = model['bufferViews'][index]
        offset = view.get('byteOffset', 0)
        return binary[offset:offset + view['byteLength']]

    def accessor_bytes(accessor, width):
        offset = accessor.get('byteOffset', 0)
        return view_bytes(accessor['bufferView'])[offset:offset + width * accessor['count']]

    replacements = {}
    removed_triangles = 0
    for mesh in model['meshes']:
        for primitive in mesh['primitives']:
            positions = model['accessors'][primitive['attributes']['POSITION']]
            points = list(struct.iter_unpack('<3f', accessor_bytes(positions, 12)))
            accessor = model['accessors'][primitive['indices']]
            index_type = {5123: 'H', 5125: 'I'}[accessor['componentType']]
            surviving = []
            for triangle in struct.iter_unpack('<' + index_type * 3,
                                               accessor_bytes(accessor, struct.calcsize(index_type))):
                p, q, r = (points[i] for i in triangle)
                ax, ay, az = (q[i] - p[i] for i in range(3))
                bx, by, bz = (r[i] - p[i] for i in range(3))
                area_squared = (ay*bz - az*by)**2 + (az*bx - ax*bz)**2 + (ax*by - ay*bx)**2
                if area_squared <= 1e-20:
                    removed_triangles += 1
                else:
                    surviving.extend(triangle)
            if len(surviving) != accessor['count']:
                view = len(model['bufferViews'])
                accessor.update(bufferView=view, byteOffset=0, count=len(surviving),
                                min=[min(surviving)], max=[max(surviving)])
                replacements[view] = struct.pack('<' + index_type * len(surviving), *surviving)
                model['bufferViews'].append({'buffer': 0, 'target': 34963})
    print(f'Car Concept: removed {removed_triangles} zero-area triangles')

    # The license excludes the marks on badges and tire sidewalls.
    # Keep the meshes, and remove the image inputs that carry those marks.
    removed_images = {3, 10, 11}
    removed_textures = {i for i, entry in enumerate(model['textures'])
                        if entry['source'] in removed_images}
    kept_materials = sorted({prim['material'] for mesh in model['meshes']
                             for prim in mesh['primitives']})
    materials = [model['materials'][i] for i in kept_materials]
    material_indices = {old: new for new, old in enumerate(kept_materials)}
    for mesh in model['meshes']:
        for prim in mesh['primitives']:
            prim['material'] = material_indices[prim['material']]
            prim.pop('extensions', None)
    for material in materials:
        if material.get('emissiveTexture', {}).get('index') in removed_textures:
            material.pop('emissiveTexture')
            material.pop('emissiveFactor')
        pbr = material.get('pbrMetallicRoughness', {})
        if pbr.get('baseColorTexture', {}).get('index') in removed_textures:
            pbr.pop('baseColorTexture')
            shade = .035 if material.get('name') == 'License' else .011
            pbr['baseColorFactor'] = [shade, shade, shade, 1]
        if material.get('normalTexture', {}).get('index') in removed_textures:
            material.pop('normalTexture')

    def retain(entries, removed):
        kept = [(i, entry) for i, entry in enumerate(entries) if i not in removed]
        return [entry for _, entry in kept], {old: new for new, (old, _) in enumerate(kept)}

    images, image_indices = retain(model['images'], removed_images)
    textures, texture_indices = retain(model['textures'], removed_textures)
    for entry in textures:
        entry['source'] = image_indices[entry['source']]
    for material in materials:
        for block in (material, material.get('pbrMetallicRoughness', {})):
            for key, value in block.items():
                if key.endswith('Texture'):
                    value['index'] = texture_indices[value['index']]

    used_views = {entry['bufferView'] for entry in model['accessors'] + images}
    removed_views = set(range(len(model['bufferViews']))) - used_views
    views, view_indices = retain(model['bufferViews'], removed_views)
    payload = bytearray()
    for old, new in view_indices.items():
        view = views[new]
        content = replacements[old] if old in replacements else view_bytes(old)
        view['byteOffset'] = len(payload)
        view['byteLength'] = len(content)
        payload.extend(content)
        payload.extend(b'\0' * (-len(payload) % 4))
    for entry in model['accessors'] + images:
        entry['bufferView'] = view_indices[entry['bufferView']]

    model.pop('extensions')
    model['extensionsUsed'] = ['KHR_materials_clearcoat', 'KHR_materials_emissive_strength',
                               'KHR_materials_transmission', 'KHR_texture_transform']
    model['asset']['copyright'] = ('Model by Unity Fan. glTF asset by Eric Chadwick, '
                                   'Darmstadt Graphics Group GmbH, 2024. CC BY 4.0.')
    model.update(materials=materials, images=images, textures=textures, bufferViews=views,
                 buffers=[{'byteLength': len(payload)}])
    document = json.dumps(model, separators=(',', ':')).encode()
    document += b' ' * (-len(document) % 4)
    return (struct.pack('<4sII', b'glTF', 2, 28 + len(document) + len(payload)) +
            struct.pack('<I4s', len(document), b'JSON') + document +
            struct.pack('<I4s', len(payload), b'BIN\0') + payload)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_bytes(prepare(args.source))
