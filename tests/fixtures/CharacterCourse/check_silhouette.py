"""Check native Character Course crop readbacks produced by --character-silhouette."""
import math
from pathlib import Path
import struct
import sys


def check(folder):
    def image(lane):
        raw = (folder / f"{lane}.bin").read_bytes()
        if len(raw) != 126 * 215 * 24:
            raise ValueError(f"Unexpected {lane} crop dimensions")
        return list(struct.iter_unpack("<5fi", raw))

    metadata = [line.split() for line in (folder / "meshes.txt").read_text().splitlines()]
    player = next(int(row[1]) for row in metadata if row[0] == "123" and row[2] == "1")
    light = next(list(map(float, row[1:])) for row in metadata if row[0] == "light")
    full, normal, horizon, flat = map(image, ("full", "normal", "horizon", "unlit"))
    if full != image("repeat") or full != image("baked"):
        raise ValueError("Frozen replay or identically baked pose differs")
    if any(not all(map(math.isfinite, p[:5])) for p in full):
        raise ValueError("Nonfinite color or depth")
    if any(f[4:] != n[4:] or f[4:] != h[4:] or f[4:] != u[4:]
           for f, n, h, u in zip(full, normal, horizon, flat)):
        raise ValueError("Coverage changed between lighting inspections")
    tested = 0
    zeros = []
    for i, pixel in enumerate(full):
        if pixel[5] != player or not (126 <= i < len(full) - 126 and 0 < i % 126 < 125):
            continue
        if all(full[i + step][5] == player for step in (-126, -1, 1, 126)):
            continue
        if max(flat[i][:3]) <= 0:
            raise ValueError("Covered player edge missing constant-color shading")
        if horizon[i][0] >= 0 or horizon[i][1] <= 0:
            continue
        if sum(v * w for v, w in zip(normal[i][:3], light)) <= 0:
            continue
        tested += 1
        if max(pixel[:3]) <= 0:
            zeros.append((414 + i % 126, 175 + i // 126))
    if not tested or zeros:
        raise ValueError(f"{len(zeros)} black samples among {tested} light-facing edges: {zeros}")
    print(f"PASS {tested} light-facing edges, finite crop, exact repeated and static pose")


if __name__ == "__main__":
    check(Path(sys.argv[1]))
