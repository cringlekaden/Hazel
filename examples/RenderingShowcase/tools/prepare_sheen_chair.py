#!/usr/bin/env python3
"""Prepare the pinned default Mango Velvet Sheen Chair for the Pavilion."""
import argparse
import hashlib
import json
from pathlib import Path
import struct


def prepare(source, destination):
    data = source.read_bytes()
    expected = 'f0af2a2b102d28d540236306ae19f8fb36842df76bd38cf76f063f9bd2853399'
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError('Use the pinned Khronos SheenChair.glb from the asset manifest')
    size, = struct.unpack_from('<I', data, 12)
    document = json.loads(data[20:20 + size])
    # Keep the source's default material assignments. Remove the trademark
    # label and unused variant records and images before redistribution.
    for key, count in {'nodes': 3, 'meshes': 3, 'materials': 3, 'accessors': 15,
                       'textures': 5, 'images': 5, 'bufferViews': 8}.items():
        document[key] = document[key][:count]
    document['scenes'][0]['nodes'] = [0, 1, 2]
    document['extensionsUsed'].remove('KHR_materials_variants')
    del document['extensions']
    for mesh in document['meshes']:
        mesh['primitives'][0].pop('extensions', None)

    last_view = document['bufferViews'][-1]
    end = last_view['byteOffset'] + last_view['byteLength']
    payload = data[28 + size:28 + size + end]
    document['buffers'][0]['byteLength'] = len(payload)
    body = json.dumps(document, separators=(',', ':')).encode()
    body += b' ' * (-len(body) % 4)
    payload += b'\0' * (-len(payload) % 4)
    header = struct.pack('<4sIIII', b'glTF', 2, 28 + len(body) + len(payload),
                         len(body), 0x4e4f534a)
    destination.write_bytes(header + body + struct.pack('<II', len(payload), 0x004e4942) + payload)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('destination', type=Path)
    args = parser.parse_args()
    prepare(args.source, args.destination)
