#!/usr/bin/env python3
"""Summarize fixed-step contact captures and check the corrected passages."""
import argparse
import csv
import math
from itertools import groupby
from pathlib import Path


def speed(row):
    return math.hypot(float(row["vx"]), float(row["vz"]))


def ticks(rows, key):
    return sorted({int(row[key]) for row in rows if int(row[key])})


def phases(row):
    return row["state"], row["destination"]


def report(path, enforce=False, extract=False):
    with path.open(newline="") as stream:
        cases = {name: list(rows) for name, rows in
                 groupby(csv.DictReader(stream, delimiter="\t"), lambda row: row["case"])}
    assert list(cases) == ["Shallow step", "Ledge drop", "Standing jump", "Sideways jump"]
    for name, rows in cases.items():
        jump, land = ticks(rows, "jumpTick"), ticks(rows, "landTick")
        raw_lands = [int(row["tick"]) for row in rows[1:] if row["rawLand"] == "1"]
        raw_losses = [int(row["tick"]) for row in rows if row["contact"] != "0"]
        fall = [int(row["tick"]) for row in rows if "Fall" in phases(row)]
        planted = [row for row in rows if "Land" in phases(row)]
        lowest = min(float(row["y"]) for row in rows)
        print(f"{name}: raw losses {len(raw_losses)}, raw lands {raw_lands}, "
              f"jump {jump}, qualified land {land}, fall {fall[:1]}, "
              f"planted {len(planted)} ticks, floor Y {lowest:.3f} m")
        if not enforce:
            continue
        if name == "Shallow step":
            assert raw_losses and raw_lands and not jump and not land and not fall and not planted, name
            assert abs(lowest) < .002 and abs(float(rows[0]["y"]) - .20) < .002, name
            assert all(speed(row) >= 1.30 and phases(row) == ("Walk", "-")
                       and row["graphGrounded"] == "1" for row in rows[34:]), name
        elif name == "Ledge drop":
            assert not jump and fall and len(land) == 1, name
            assert land[0] >= raw_lands[-1] and fall[0] < raw_lands[-1], name
            # Check the first landing and the next 24 ticks on the lower
            # platform. Held Extract travel can later reach its far edge.
            plateau = rows[land[0] - 1:land[0] + 24]
            assert len(plateau) == 25 and all(abs(float(row["y"]) + 1) < .002 for row in plateau), name
        else:
            assert len(jump) == len(land) == 1 and fall and raw_lands, name
            assert land[0] > jump[0] and 0 <= land[0] - raw_lands[-1] <= 2, name
            takeoff = rows[jump[0] - 1]
            raw_touchdown = raw_lands[-1]
            assert takeoff["rawJump"] == "1", name
            if name == "Standing jump":
                assert planted and len(planted) >= 24 and max(map(speed, rows)) < .01, name
                assert all(math.hypot(float(row["x"]) - float(takeoff["x"]),
                                      float(row["z"]) - float(takeoff["z"])) < .001 for row in rows), name
            else:
                assert not planted, name
                airtime = rows[jump[0] - 1:raw_touchdown]
                span = [speed(row) for row in airtime]
                print(f"  airborne resolved speed {min(span):.4f}–{max(span):.4f} m/s")
                assert min(span) > 1.30 and max(span) < 1.38, name
                if extract:
                    assert abs(speed(takeoff) - speed(rows[jump[0] - 2])) < .002, name
                assert phases(rows[raw_touchdown + 8]) == ("Walk", "-"), name


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("--enforce", action="store_true")
    parser.add_argument("--extract", action="store_true")
    args = parser.parse_args()
    report(args.trace, args.enforce, args.extract)
