#!/usr/bin/env python3
"""Pack the pinned Khronos Flight Helmet for lossless source and 1K preview studies."""
import argparse
from copy import deepcopy
import hashlib
import io
import json
from pathlib import Path
import struct

from PIL import Image

PAVILION = Path(__file__).resolve().parents[1] / 'Assets/Pavilion'
TRANSMISSION = 'KHR_materials_transmission'


def pack(doc, files):
    document = deepcopy(doc)
    buffer, = document['buffers']
    data = bytearray(files[buffer.pop('uri')])
    if len(data) != buffer['byteLength']:
        raise ValueError('Khronos geometry buffer length differs from its declaration')
    for image in document['images']:
        payload = files[image.pop('uri')]
        if not payload.startswith(b'\x89PNG\r\n\x1a\n'):
            raise ValueError('Pinned Flight Helmet images must be PNG')
        data.extend(b'\0' * (-len(data) % 4))
        image['bufferView'] = len(document['bufferViews'])
        image['mimeType'] = 'image/png'
        document['bufferViews'].append(dict(buffer=0, byteOffset=len(data), byteLength=len(payload)))
        data.extend(payload)
    buffer['byteLength'] = len(data)
    data.extend(b'\0' * (-len(data) % 4))
    metadata = json.dumps(document, separators=(',', ':')).encode('utf-8')
    metadata += b' ' * (-len(metadata) % 4)
    return (struct.pack('<4sII', b'glTF', 2, 28 + len(metadata) + len(data))
            + struct.pack('<I4s', len(metadata), b'JSON') + metadata
            + struct.pack('<I4s', len(data), b'BIN\0') + data)


def opaque_preview(doc):
    preview = deepcopy(doc)
    if preview.pop('extensionsUsed', []) != [TRANSMISSION] or preview.get('extensionsRequired'):
        raise ValueError('Unexpected Flight Helmet extension set')
    lens, = (material for material in preview['materials'] if 'extensions' in material)
    if lens.pop('extensions') != {TRANSMISSION: {'transmissionFactor': 1.0}}:
        raise ValueError('Unexpected source lens transmission')
    # Preserve the existing Pavilion compatibility finish while testing data
    # fidelity on the other surfaces. The faithful GLB retains the source lens.
    lens['name'] = 'Smoked bronze lenses (opaque)'
    lens['pbrMetallicRoughness'] = {
        'baseColorFactor': [.20, .15, .095, 1], 'metallicFactor': .82, 'roughnessFactor': .16}
    lens.pop('normalTexture', None)
    lens.pop('occlusionTexture', None)
    return preview


def preview_images(document, files):
    # Preserve component count and channels. Match the earlier 1024-pixel
    # footprint so loss from JPEG can be isolated from resolution changes.
    admitted = files.copy()
    for texture in document['images']:
        uri = texture['uri']
        with Image.open(io.BytesIO(files[uri])) as image:
            if max(image.size) > 1024:
                image.thumbnail((1024, 1024), Image.Resampling.LANCZOS)
                result = io.BytesIO()
                image.save(result, format='PNG')
                admitted[uri] = result.getvalue()
    return admitted


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='Directory containing the pinned Khronos files')
    parser.add_argument('output', type=Path, help='New directory for the study GLBs')
    parser.add_argument('--full-resolution-preview', action='store_true',
                        help='Also pack the opaque compatibility finish with original PNGs')
    args = parser.parse_args()
    ledger = json.loads((PAVILION / 'asset-downloads.json').read_text())
    files = {}
    for record in ledger['files']:
        name = record['file']
        if name in ('FlightHelmet.gltf', 'FlightHelmet.bin') or name.startswith('FlightHelmet_Materials_'):
            payload = (args.source / name).read_bytes()
            if hashlib.sha256(payload).hexdigest() != record['sha256']:
                parser.error(f'Pinned SHA-256 differs for {name}')
            files[name] = payload
    document = json.loads(files['FlightHelmet.gltf'])
    faithful = pack(document, files)
    preview = pack(opaque_preview(document), preview_images(document, files))
    args.output.mkdir(parents=True)
    (args.output / 'FlightHelmet-faithful.glb').write_bytes(faithful)
    (args.output / 'FlightHelmet-opaque-preview.glb').write_bytes(preview)
    if args.full_resolution_preview:
        (args.output / 'FlightHelmet-opaque-full-resolution.glb').write_bytes(
            pack(opaque_preview(document), files))
    (args.output / 'LICENSE.md').write_bytes((PAVILION / 'FlightHelmet/LICENSE.md').read_bytes())


if __name__ == '__main__':
    main()
