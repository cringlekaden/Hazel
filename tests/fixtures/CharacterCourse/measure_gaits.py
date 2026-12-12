#!/usr/bin/env python3
"""Report contact windows and cancellation speed from independent source FK."""
from itertools import groupby
import statistics
import sys
from pathlib import Path

from root_motion import Reference, LOOP_SPEEDS


def report(source):
    ref = Reference(source)
    nodes = {ref.nodes[node].get("name"): index for index, (node, _) in enumerate(ref.hierarchy)}
    for clip, name, end in ((1, "Walk_Loop", 32), (2, "Jog_Fwd_Loop", 22)):
        poses = [ref.pose(clip, frame / 24) for frame in range(end + 1)]
        print(name, f"duration {end / 24:.6f} s, authored +Z {LOOP_SPEEDS[name]:.2f} m/s")
        for side in ("L", "R"):
            toe = nodes[f"DEF-toe.{side}"]
            # Below 35 mm and traveling opposite the locomotion direction.
            # Report all matching source intervals. This is a toe proxy,
            # independent of Hazel playback and distinct from a plant marker.
            support = []
            for frame in range(end):
                before, after = poses[frame][toe], poses[frame + 1][toe]
                speed = (before[14] - after[14]) * 24
                if max(before[13], after[13]) < .035 and speed > LOOP_SPEEDS[name] * .5:
                    support.append((frame, speed))
            for _, group in groupby(enumerate(support), lambda item: item[1][0] - item[0]):
                window = [entry for _, entry in group]
                first, last = window[0][0], window[-1][0] + 1
                print(f"  {side} {first}/24 to {last}/24 s "
                      f"({first / 24:.4f}–{last / 24:.4f} s), {100 * (last - first) / end:.1f}% of cycle, "
                      f"median cancellation {statistics.median(speed for _, speed in window):.3f} m/s")


if __name__ == "__main__":
    report(Path(sys.argv[1]))
