#!/usr/bin/env python3
"""Compare resolved and projected motion from the native Character Course trace."""
import argparse
import csv
from itertools import groupby
from pathlib import Path


def runs(path):
    with path.open(newline="") as trace:
        return {
            case: list(rows)
            for case, rows in groupby(csv.DictReader(trace, delimiter="\t"),
                                      key=lambda row: (row["camera"], row["key"], row["run"]))
        }


def report(path, baseline=None, enforce=False):
    cases = runs(path)
    if len(cases) != 16 or any(len(rows) != 60 for rows in cases.values()):
        raise ValueError(f"Missing course cases in {path}")
    prior = runs(baseline) if baseline else None
    for case, rows in cases.items():
        camera, key, run = case
        lateral = key in "AD"
        position = "feetX" if lateral else "feetZ"
        projected = "pixelX" if lateral else "pixelY"
        world_sign = -1 if key in "AW" else 1
        pixel_sign = -1 if key in "AS" else 1
        assert {0, 1, 2} <= {int(row["ticks"]) for row in rows}
        assert all(row["taa"] == "0" for row in rows)
        if prior:
            assert [(r["ticks"], r["feetX"], r["feetZ"], r["yaw"], r["clipTime"]) for r in prior[case]] == [
                (r["ticks"], r["feetX"], r["feetZ"], r["yaw"], r["clipTime"]) for r in rows], case
        moving = rows[8:]
        assert max(float(r["yaw"]) for r in moving[16:]) - min(float(r["yaw"]) for r in moving[16:]) < 1e-5
        world_steps = [world_sign * (float(b[position]) - float(a[position]))
                       for a, b in zip(moving, moving[1:])]
        displacements = [pixel_sign * (float(b[projected]) - float(a[projected]))
                         for a, b in zip(moving, moving[1:])]
        reversals = sum(delta < -.01 for delta in displacements)
        worst = max(0, -min(displacements))
        print(f"{camera:6} {key} {'run ' if run == '1' else 'walk'} "
              f"{reversals:2} projected reversals, max {worst:.4f} px")
        assert max(world_steps) > 0 and min(world_steps) >= -1e-5
        if prior or enforce:
            assert not reversals, case
            assert any(delta > .01 and b["ticks"] == "0"
                       for delta, b in zip(displacements, moving[1:])), case


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--enforce", action="store_true", help="Require monotonic projected motion without a baseline")
    options = parser.parse_args()
    report(options.trace, options.baseline, options.enforce)
