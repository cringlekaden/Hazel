#!/usr/bin/env python3
"""Create the matched Filament scene and orient the frozen photo for cmgen."""
import argparse
import json
from pathlib import Path
import struct

import numpy as np


def write_fixture(geometry, output):
    mesh = geometry.read_bytes()
    vertex, index, _, vertices, indices = struct.unpack_from("<QQQII", mesh, 24)
    if mesh[:8] != b"HZGEOM01" or struct.unpack_from("<I", mesh, 60)[0] != 64:
        raise RuntimeError("Expected frozen 64-byte Direct_v1 mesh")
    vertex_data = np.ndarray((vertices, 16), "<f4", mesh, vertex)
    positions, normals = vertex_data[:, :3].copy(), vertex_data[:, 3:6].copy()
    triangles = np.frombuffer(mesh, "<u4", count=indices, offset=index)
    scale = .54 / float(max(positions[:, 0]))
    payload = [positions.tobytes(), normals.tobytes(), triangles.tobytes()]
    materials = [{"name": str(i + 700), "pbrMetallicRoughness": {
        "baseColorFactor": [.02, .012, .005, 1], "metallicFactor": i % 2,
        "roughnessFactor": .08 if i < 2 else .7}} for i in range(4)]
    nodes = [dict(name=str(i + 700), mesh=i, translation=[-1 if i % 2 == 0 else 1,
             .65 if i < 2 else -.65, 0], scale=[scale] * 3) for i in range(4)]
    document = dict(asset={"version": "2.0"}, scene=0, scenes=[{"nodes": list(range(4))}],
        nodes=nodes, materials=materials,
        meshes=[dict(primitives=[dict(indices=2, material=i,
                 attributes={"POSITION": 0, "NORMAL": 1})]) for i in range(4)],
        accessors=[{"bufferView": 0, "componentType": 5126, "type": "VEC3", "count": vertices,
                    "min": positions.min(axis=0).tolist(), "max": positions.max(axis=0).tolist()},
                   {"bufferView": 1, "componentType": 5126, "type": "VEC3", "count": vertices},
                   {"bufferView": 2, "componentType": 5125, "type": "SCALAR", "count": indices}],
        buffers=[{"byteLength": sum(map(len, payload))}],
        bufferViews=[{"buffer": 0, "byteOffset": sum(map(len, payload[:i])), "byteLength": len(data)}
                     for i, data in enumerate(payload)])
    metadata = json.dumps(document, separators=(",", ":")).encode()
    metadata += b" " * (-len(metadata) % 4)
    binary = b"".join(payload)
    output.write_bytes(struct.pack("<4sIIII", b"glTF", 2, 28 + len(binary) + len(metadata),
                        len(metadata), 0x4e4f534a) + metadata +
                        struct.pack("<II", len(binary), 0x004e4942) + binary)


def orient_photo(source, output):
    with source.open("rb") as stream:
        if not stream.readline().startswith(b"#?"):
            raise ValueError("Expected Radiance HDR")
        while stream.readline().strip():
            pass
        if stream.readline().split() != [b"-Y", b"512", b"+X", b"1024"]:
            raise ValueError("Expected frozen Studio Small 09 1k orientation and extent")
        with output.open("wb") as dest:
            dest.write(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 512 +X 1024\n")
            for _ in range(512):
                if stream.read(4) != b"\x02\x02\x04\x00":
                    raise ValueError("Expected channel-packed Radiance scanlines")
                dest.write(b"\x02\x02\x04\x00")
                for _ in range(4):
                    channel = bytearray()
                    while len(channel) < 1024:
                        count, = stream.read(1)
                        if count == 0:
                            raise ValueError("Invalid RGBE run")
                        channel.extend(stream.read(1) * (count - 128) if count > 128 else
                                       stream.read(count))
                    if len(channel) != 1024:
                        raise ValueError("Invalid RGBE scanline size")
                    # cmgen mirrors X and starts longitude at +Z. Hazel starts at +X.
                    channel = channel[256:] + channel[:256]
                    for offset in range(0, 1024, 128):
                        dest.write(b"\x80" + channel[offset:offset + 128])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("assets", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    write_fixture(args.assets / "Reference/Direct_v1/geometry/Sphere.hgeom", args.output / "spheres.glb")
    orient_photo(args.assets / "Reference/IBL_v1/Sources/Photo.hdr", args.output / "Photo-Hazel-axis.hdr")


if __name__ == "__main__":
    main()
