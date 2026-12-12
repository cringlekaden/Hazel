"""Build a compact analytic glTF with known planar transforms and a rigid attachment."""
import json
import math
import struct
import sys
import tempfile
from pathlib import Path

from root_motion import Tracks

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "SkeletalAnimation"))
from generate import generate


def build(destination):
    with tempfile.TemporaryDirectory() as folder:
        base = Path(folder) / "source.glb"
        generate(base)
        payload = base.read_bytes()
    size, = struct.unpack_from("<I", payload, 12)
    doc = json.loads(payload[20:20 + size])
    channels = Tracks(doc, bytearray(payload[28 + size:]), buffer=0)
    doc["buffers"][0]["uri"] = destination.with_suffix(".bin").name
    # Two-second linear walk with a nonzero origin and vertical travel. The
    # turning controls traverse a square sequence of exact key yaw rotations.
    for name, yaw, distance in (("Linear", 0, 2), ("Left", math.pi / 2, .5),
                                ("Right", -math.pi / 2, .5), ("Winding", 2 * math.pi, 0)):
        clip = dict(name=name, channels=[], samplers=[])
        times = [i / 4 for i in range(9)]
        angles = [yaw * t / 2 for t in times]
        positions = [(1 + distance * t / 2, t / 4 if name == "Linear" else 0, 0) for t in times]
        channels.planar(clip, 0, times, positions, angles)
        doc["animations"].append(clip)
    destination.write_text(json.dumps(doc, separators=(",", ":")))
    destination.with_suffix(".bin").write_bytes(channels.data)


if __name__ == "__main__":
    build(Path(sys.argv[1]))
