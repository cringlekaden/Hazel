"""Offline Basis admission and independent authored color controls."""
import base64
import copy
import hashlib
import json
import struct


def basis_imports(run, descriptor, assets, gltf_root, document, geometry, pack_fixture, fixtures):
    document = copy.deepcopy(document)
    document['extensionsUsed'] = [x for x in document.get('extensionsUsed', []) if x != 'EXT_texture_webp']
    document['extensionsUsed'].append('KHR_texture_basisu')
    document['extensionsRequired'] = [x for x in document.get('extensionsRequired', []) if x != 'EXT_texture_webp']
    document['extensionsRequired'].append('KHR_texture_basisu')
    texture = document['textures'][0]
    core = texture.pop('source')
    index = len(document['images'])
    texture['extensions'] = {'KHR_texture_basisu': {'source': index}}
    document['images'].append({})
    model = gltf_root/'Basis.gltf'

    def admit(name, cooked=True, diagnostic=None):
        destination = assets/'Imported'/name
        result = run(['import-gltf', descriptor, model, 'Imported/'+name])
        if (result.returncode == 0) != (diagnostic is None):
            raise RuntimeError(name + ': ' + result.stdout + result.stderr)
        if diagnostic:
            if diagnostic not in result.stderr or destination.exists():
                raise RuntimeError('Invalid Basis input did not fail atomically: '+result.stderr)
            return None
        if not cooked and ('using core fallback' not in result.stdout or list((destination/'images').glob('*.htex'))):
            raise RuntimeError('Optional Basis fallback was not selected and diagnosed')
        return next((destination/'images').glob('*.htex' if cooked else '*.tga')).read_bytes()

    cases = {}
    for entry in (fixtures/'SHA256SUMS').read_text().splitlines():
        digest, filename = entry.split()
        encoded = (fixtures/filename).read_bytes()
        if hashlib.sha256(encoded).hexdigest() != digest:
            raise RuntimeError('Changed texture fixture: '+filename)
        cases[filename] = encoded
        (gltf_root/filename).write_bytes(encoded)
        candidate = copy.deepcopy(document)
        candidate['images'][index] = {'uri': filename}
        linear = 'Zstandard' in filename
        if linear:
            for material in candidate['materials']:
                pbr = material.get('pbrMetallicRoughness', {})
                if 'baseColorTexture' in pbr:
                    pbr['metallicRoughnessTexture'] = pbr.pop('baseColorTexture')
        model.write_text(json.dumps(candidate), encoding='utf-8')
        data = admit('Basis'+filename.split('.')[0])
        if data[:8] != b'HZTEX001' or struct.unpack_from('<III', data, 8) != (16, 8, 5):
            raise RuntimeError('Cooked Basis dimensions or mip count changed')
        for level in range(5):
            width, height, offset, length = struct.unpack_from('<IIQQ', data, 32+40*level)
            expected = (40+40*level, 200-30*level, 70+20*level,
                        64+40*level if '-RGBA' in filename else 255)
            if (width, height, length) != (16>>level, max(1, 8>>level), width*height*4):
                raise RuntimeError('Cooked Basis mip storage changed')
            if any(abs(a-expected[i % 4]) > 12 for i, a in enumerate(data[offset:offset+length])):
                raise RuntimeError('Basis exceeded a 12-byte/channel source tolerance: '+filename)
    result = run(['reimport-gltf', descriptor, 'Imported/BasisETC1S-RGBA/Import.himport'])
    if result.returncode or '(unchanged)' not in result.stdout:
        raise RuntimeError('Unchanged Basis reimport did not preserve its accepted generation')
    encoded = cases['ETC1S-RGBA.ktx2']
    candidate = copy.deepcopy(document)
    candidate['images'][index] = {'uri': 'data:image/ktx2;base64,'+base64.b64encode(encoded).decode()}
    model.write_text(json.dumps(candidate), encoding='utf-8')
    admit('BasisDataURI')
    offset = (len(geometry)+3) & ~3
    combined = geometry.ljust(offset, b'\0') + encoded
    candidate['buffers'][0] = {'byteLength': len(combined)}
    candidate['images'][index] = {'bufferView': len(candidate['bufferViews']), 'mimeType': 'image/ktx2'}
    candidate['bufferViews'].append({'buffer': 0, 'byteOffset': offset, 'byteLength': len(encoded)})
    model = gltf_root/'BasisEmbedded.glb'
    padded = combined + b'\0'*(-len(combined)%4)
    pack_fixture(model, candidate, struct.pack('<II',len(padded),0x004e4942)+padded)
    admit('BasisEmbedded')
    model = gltf_root/'Basis.gltf'
    document['images'][index] = {'uri': 'InvalidBasis.ktx2'}
    model.write_text(json.dumps(document), encoding='utf-8')
    invalid = gltf_root/'InvalidBasis.ktx2'
    invalid.write_bytes(encoded[:50])
    admit('BasisRequiredTruncated', diagnostic='KHR_texture_basisu')
    invalid.write_bytes(encoded[:-1])
    admit('BasisRequiredTruncatedLevel', diagnostic='KHR_texture_basisu')
    for name, at, value in [('Dimensions', 20, 65536), ('Depth', 28, 1),
                             ('Levels', 40, 0xffffffff), ('Scheme', 44, 3)]:
        bad = bytearray(encoded)
        struct.pack_into('<I', bad, at, value)
        invalid.write_bytes(bad)
        admit('BasisInvalid'+name, diagnostic='KHR_texture_basisu')
    candidate = copy.deepcopy(document)
    for material in candidate['materials']:
        pbr = material.get('pbrMetallicRoughness', {})
        if 'baseColorTexture' in pbr:
            pbr['metallicRoughnessTexture'] = pbr.pop('baseColorTexture')
    model.write_text(json.dumps(candidate), encoding='utf-8')
    bad = bytearray(cases['UASTC-Zstandard-RGB.ktx2'])
    frame = struct.unpack_from('<Q', bad, 80)[0]
    bad[frame:frame+4] = b'BAD!'
    invalid.write_bytes(bad)
    admit('BasisInvalidZstandardFrame', diagnostic='KHR_texture_basisu')
    invalid.write_bytes(encoded)
    admit('BasisInvalidTransfer', diagnostic='DFD transfer')
    bad = bytearray(encoded)
    dfd = struct.unpack_from('<I', bad, 48)[0]
    bad[dfd+30] = 0
    invalid.write_bytes(bad)
    model.write_text(json.dumps(document), encoding='utf-8')
    admit('BasisInvalidDFDSample', diagnostic='DFD primary sample')
    document['extensionsRequired'].remove('KHR_texture_basisu')
    document['textures'][0]['source'] = core
    model.write_text(json.dumps(document), encoding='utf-8')
    admit('BasisOptionalFallback', cooked=False)
    print('PASS: Basis ETC1S, UASTC and Zstandard RGB/RGBA authored mips, external/embedded/data URI, fallback and rejected inputs', flush=True)
