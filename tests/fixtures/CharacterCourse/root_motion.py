"""Add reproducible actor trajectories to the CC0 Character Course source."""
import copy
import math
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "SkeletalLocomotion"))
from compare_source import Reference, lerp, normalized, rotation

LOOP_SPEEDS = {"Walk_Loop": 1.09, "Jog_Fwd_Loop": 5.90}
MOTION_TAKES = {"Walk": "Walk_Travel_Loop", "Run": "Jog_Fwd_Travel_Loop",
                "Turn Left": "Step_Turn_Left_90", "Turn Right": "Step_Turn_Right_90"}
TURN_DURATION = 1.5


class Tracks:
    def __init__(self, document, data, buffer=0):
        self.doc, self.data, self.buffer = document, data, buffer

    def accessor(self, rows, kind):
        offset = len(self.data)
        width = len(rows[0])
        for row in rows:
            self.data.extend(struct.pack("<" + "f" * width, *row))
        views, accessors = self.doc["bufferViews"], self.doc["accessors"]
        views.append(dict(buffer=self.buffer, byteOffset=offset, byteLength=len(self.data) - offset))
        field = dict(bufferView=len(views) - 1, componentType=5126, type=kind, count=len(rows))
        if kind == "SCALAR":
            field.update(min=[rows[0][0]], max=[rows[-1][0]])
        accessors.append(field)
        self.doc["buffers"][self.buffer]["byteLength"] = len(self.data)
        return len(accessors) - 1

    def channel(self, clip, node, path, time, rows):
        values = self.accessor(rows, "VEC4" if path == "rotation" else "VEC3")
        clip["channels"].append(dict(sampler=len(clip["samplers"]), target=dict(node=node, path=path)))
        clip["samplers"].append(dict(input=time, output=values, interpolation="LINEAR"))

    def planar(self, clip, node, times, positions, angles):
        time = self.accessor([(t,) for t in times], "SCALAR")
        self.channel(clip, node, "translation", time, positions)
        self.channel(clip, node, "rotation", time, [(0, math.sin(a / 2), 0, math.cos(a / 2)) for a in angles])


def duration(clip, document):
    return max(document["accessors"][sampler["input"]]["max"][0] for sampler in clip["samplers"])


def smooth(value):
    value = min(1., max(0., value))
    return value * value * (3 - 2 * value)


def add_trajectories(source, document, output):
    ref = Reference(source)
    channels = Tracks(document, bytearray(ref.buffers[0]))
    node = len(document["nodes"])
    scene = document["scenes"][document.get("scene", 0)]
    document["nodes"].append(dict(name="Locomotion trajectory", children=scene["nodes"]))
    scene["nodes"] = [node]
    takes = {take["name"]: take for take in document["animations"]}

    for state, original in (("Walk", "Walk_Loop"), ("Run", "Jog_Fwd_Loop")):
        clip = takes[original]
        clip["name"] = MOTION_TAKES[state]
        end = duration(clip, document)
        # Pin the linear endpoint to an exactly representable ozz vector key.
        # This changes stride length by under 2 mm on these two takes.
        distance, = struct.unpack("<e", struct.pack("<e", LOOP_SPEEDS[original] * end))
        channels.planar(clip, node, [0., end], [(0, 0, 0), (0, 0, distance)], [0, 0])

    # Create stepped turn takes from the same mannequin and takes. The
    # trajectory is authored here while the underlying hips and steps come from
    # the source walk. Static idle samples provide symmetric head/tail handles.
    times = [i / 24 for i in range(round(24 * TURN_DURATION) + 1)]
    time = channels.accessor([(t,) for t in times], "SCALAR")
    template = dict(channels=[], samplers=[])
    walk_time = [min(1., max(0., (t - .16) / 1.16)) * (32 / 24) for t in times]
    weights = [smooth((t - .08) / .25) * smooth((TURN_DURATION - t - .08) / .25) for t in times]
    for joint, _ in ref.hierarchy:
        for component, path in enumerate(("translation", "rotation", "scale")):
            idle = ref.local(0, joint, 0)[component]
            rows = []
            for wt, weight in zip(walk_time, weights):
                walk = ref.local(1, joint, wt)[component]
                rows.append(rotation(normalized(idle), normalized(walk), weight, True)
                            if path == "rotation" else lerp(idle, walk, weight))
            # Preserve static idle offsets at the handles, including tracks
            # whose only difference from the rig is their constant offset.
            default = ((0, 0, 0), (0, 0, 0, 1), (1, 1, 1))[component]
            rest = tuple(ref.nodes[joint].get(path, default))
            if rows[0] != rest or any(row != rows[0] for row in rows[1:]):
                channels.channel(template, joint, path, time, rows)

    for sign, name in ((1, MOTION_TAKES["Turn Left"]), (-1, MOTION_TAKES["Turn Right"])):
        clip = copy.deepcopy(template)
        clip["name"] = name
        angles = [sign * math.pi / 2 * smooth((t - .22) / 1.03) for t in times]
        positions = [(sign * .36 * (1 - math.cos(a)), 0, .36 * math.sin(abs(a))) for a in angles]
        channels.planar(clip, node, times, positions, angles)
        document["animations"].append(clip)
    (output / document["buffers"][0]["uri"]).write_bytes(channels.data)
    return f"node:{node}"
