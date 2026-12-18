#!/usr/bin/env python3
"""Analyze raw forward captures and export matched previews. Requires NumPy and Pillow."""
import argparse
import csv
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

from raw_forward_diagnostics import FLAGS, STAGES


PIXEL = np.dtype([("rgba", "<f4", (4,)), ("id", "<i4"), ("depth", "<f4")])
LUMA = np.array([.2126, .7152, .0722])
HOTSPOTS = {
    "arrival": ((588, 189), (581, 219)),
    "exhibit": ((649, 9), (652, 9)),
    "helmet": ((451, 174), (444, 176)),
}


def read(path, width, height):
    # Hazel offscreen readbacks start at the bottom-left. Present top-left coordinates.
    return np.fromfile(path, dtype=PIXEL).reshape(height, width)[::-1]


def decode(capture):
    rgb = capture["rgba"][..., :3]
    covered = capture["id"] != -1
    encoded = np.all((rgb >= 0) & (rgb < 2**24) & (rgb == np.floor(rgb)), axis=-1)
    classification = np.where((covered & encoded)[..., None], rgb, 0).astype(np.uint32)
    counts = {}
    first = np.full(covered.shape, -1, dtype=np.int8)
    for i, stage in enumerate(STAGES):
        bits = (classification[..., i // 4] >> (i % 4 * 6)) & 63
        first[(first == -1) & ((bits & 7) != 0)] = i
        for j, flag in enumerate(FLAGS):
            number = np.count_nonzero(bits & (1 << j))
            if number:
                counts.setdefault(stage, {})[flag] = int(number)
    return counts, first, int(np.count_nonzero(covered & ~encoded))


def reference(directory, baseline, output):
    summary = {}
    with (directory / "regions.csv").open() as regions:
        for row in csv.DictReader(regions):
            clip = row["clip"]
            left, top, width, height = (int(row[key]) for key in ("x", "top", "width", "height"))
            grids = (1, 4, 8, 16, 32)
            full = read(baseline / f"{clip}-fixed-1000.raw", 960, 540)
            point = read(directory / f"{clip}-grid1-0.raw", width, height)
            full = full[top:top + height, left:left + width]
            measurements = {
                "crop_center_same_id_fraction": float(np.mean(point["id"] == full["id"])),
                "crop_center_hdr_max_abs_error_same_id": float(np.max(
                    np.abs(point["rgba"] - full["rgba"])[point["id"] == full["id"]])),
                "sites": {},
            }
            for label, (x, y) in zip(("audited", "nearby"), HOTSPOTS[clip]):
                site = measurements["sites"][label] = {"x": x, "y": y, "grids": {}}
                iy, ix = y - top, x - left
                owner = point["id"][iy, ix]
                site["id"] = int(owner)
                for grid in grids:
                    paths = [directory / f"{clip}-grid{grid}-{index}.raw" for index in range(grid * grid)]
                    if not all(path.exists() for path in paths):
                        continue
                    samples = np.array([read(path, width, height)[iy, ix] for path in paths], dtype=PIXEL)
                    owners = samples["id"] == owner
                    luma = samples["rgba"][:, :3] @ LUMA
                    site["grids"][grid * grid] = {
                        "mean_luma": float(np.mean(luma)),
                        "peak_luma": float(np.max(luma)),
                        "center_owner_coverage": float(np.mean(owners)),
                        "mean_luma_given_center_owner": float(np.mean(luma[owners])) if owners.any() else None,
                        "owner_count": int(len(np.unique(samples["id"]))),
                    }
            summary[clip] = measurements
    output.write_text(json.dumps(summary, indent=2) + "\n")


def preview(raw, stops):
    color = np.maximum(np.nan_to_num(raw[..., :3], nan=0, posinf=0, neginf=0), 0) * 2**stops
    color = color / (1 + color)
    color = np.where(color <= .0031308, color * 12.92, 1.055 * color**(1 / 2.4) - .055)
    return Image.fromarray(np.rint(color * 255).astype(np.uint8))


def pair(left, right, labels):
    width, height = left.size
    image = Image.new("RGB", (width * 2, height + 28), (16, 19, 24))
    image.paste(left, (0, 28))
    image.paste(right, (width, 28))
    draw = ImageDraw.Draw(image)
    for x, label in zip((10, width + 10), labels):
        draw.text((x, 8), label, fill=(238, 243, 248))
    return image


def video(out, frames, fps):
    import imageio_ffmpeg
    frames = iter(frames)
    first = next(frames)
    writer = imageio_ffmpeg.write_frames(str(out), first.size, fps=fps, codec="libx264",
                                        pix_fmt_in="rgb24", pix_fmt_out="yuv420p",
                                        macro_block_size=2, output_params=["-movflags", "+faststart", "-crf", "15"])
    writer.send(None)
    try:
        writer.send(first.tobytes())
        for image in frames:
            writer.send(image.tobytes())
    finally:
        writer.close()


def compare(before, after, output, width, height, stops, videos):
    output.mkdir(parents=True, exist_ok=True)
    summary = {}
    for path in sorted(before.glob("*.raw")):
        match = after / path.name
        if not match.exists():
            continue
        a, b = (read(file, width, height) for file in (path, match))
        same_id = a["id"] == b["id"]
        same_depth = a["depth"].view("<u4") == b["depth"].view("<u4")
        same_rgba = np.all(a["rgba"].view("<u4") == b["rgba"].view("<u4"), axis=-1)
        delta = np.abs(a["rgba"][..., :3].astype(np.float64) - b["rgba"][..., :3])
        summary[path.stem] = {
            "id_changed": int(np.count_nonzero(~same_id)),
            "depth_changed": int(np.count_nonzero(~same_depth)),
            "rgba_changed": int(np.count_nonzero(~same_rgba)),
            "max_rgb_delta": float(np.max(delta)),
        }
        if "-fixed-" in path.stem or width < 128:
            left, right = [preview(image["rgba"], stops) for image in (a, b)]
            if width < 128:
                left, right = [im.resize((width * 4, height * 4), Image.Resampling.NEAREST) for im in (left, right)]
            pair(left, right, ("Baseline", "Candidate")).save(output / (path.stem + ".png"))
            name = path.stem.split("-", 1)[0]
            if name in HOTSPOTS:
                for label, (x, y) in zip(("audited", "nearby"), HOTSPOTS[name]):
                    box = (max(0, x - 24), max(0, y - 24), min(width, x + 24), min(height, y + 24))
                    crops = [im.crop(box).resize((288, 288), Image.Resampling.NEAREST) for im in (left, right)]
                    pair(*crops, ("Baseline", "Candidate")).save(output / f"{name}-{label}-crop.png")
    (output / "comparison.json").write_text(json.dumps(summary, indent=2) + "\n")
    if videos:
        for clip in HOTSPOTS:
            for motion in ("slow", "subpixel"):
                paths = sorted(before.glob(f"{clip}-{motion}-*.raw"))
                if not paths:
                    continue
                def pairs():
                    for path in paths:
                        a, b = (read(file, width, height) for file in (path, after / path.name))
                        yield pair(preview(a["rgba"], stops), preview(b["rgba"], stops),
                                   ("Baseline | raw HDR preview", "Candidate | raw HDR preview"))
                video(output / f"{clip}-{motion}.mp4", pairs(), 30)


def flags(directory, output, width, height):
    output.mkdir(parents=True, exist_ok=True)
    summary = {}
    for path in sorted(directory.glob("*.raw")):
        capture = read(path, width, height)
        counts, first, nonintegral = decode(capture)
        summary[path.stem] = {"stage_counts": counts, "nonintegral_covered_pixels": nonintegral}
        color = np.zeros((*first.shape, 3), dtype=np.uint8)
        color[capture["id"] != -1] = (32, 36, 46)
        color[first >= 0] = (255, 75, 100)
        code = capture["rgba"][..., 0]
        defined = np.where((code >= 0) & (code < 2**24) & (code == np.floor(code)), code, 0).astype("u4")
        basis = (defined & ((32 << 6) | (32 << 12))) != 0
        color[basis & (first < 0)] = (253, 188, 74)
        Image.fromarray(color).save(output / (path.stem + ".png"))
    (output / "flags.json").write_text(json.dumps(summary, indent=2) + "\n")


def check_basis(directory):
    """Compare the analytically singular pixel to a regular frame on the same UV chart."""
    for degenerate, regular in (("normal", "regular"), ("mapped-normal", "mapped-regular"),
                                ("mapped-tangent", "mapped-regular")):
        sample, control = (read(directory / (name + ".raw"), 64, 64)[39, 32]
                           for name in (degenerate, regular))
        if sample["id"] == -1 or sample["id"] != control["id"] or sample["depth"] != control["depth"]:
            raise ValueError(f"{degenerate}: expected matching covered samples at (32, 39)")
        expected = control["rgba"][:3]
        if not np.isfinite(expected).all() or np.min(expected) <= 0:
            raise ValueError(f"{regular}: invalid lit control at (32, 39)")
        np.testing.assert_allclose(sample["rgba"][:3], expected, rtol=1e-5, atol=1e-6,
                                   err_msg=f"{degenerate}: incorrect shading at (32, 39)")
    print("PASS regular and recovered basis shading at (32, 39)")


def check_extended(directory):
    check_basis(directory)
    for repaired, control in (("collapsed-chart", "regular"), ("coat-collapse", "coat-map"),
                              ("anisotropy", "anisotropy-regular")):
        a, b = (read(directory / (k + ".raw"), 64, 64)[39, 32] for k in (repaired, control))
        np.testing.assert_allclose(a["rgba"], b["rgba"], rtol=1e-5, atol=1e-6, err_msg=repaired)
        if a["id"] == -1 or a["id"] != b["id"] or a["depth"] != b["depth"]:
            raise ValueError(f"{repaired}: regression sample changed coverage")
    regular = read(directory / "regular.raw", 64, 64)
    clipped = read(directory / "near-plane.raw", 64, 64)
    coplanar = read(directory / "coplanar.raw", 64, 64)
    separated = read(directory / "depth-separated.raw", 64, 64)
    np.testing.assert_array_equal(coplanar["id"], regular["id"])
    np.testing.assert_array_equal(coplanar["depth"], regular["depth"])
    covered = regular["id"] != -1
    np.testing.assert_array_equal(separated["id"][covered], 17)
    np.testing.assert_allclose(separated["depth"][covered], .5 - 1 / 131072, atol=1e-7, rtol=0)
    # Corner zero is at NDC z=-2. The other two are at z=0. Thus
    # device depth is -.5 + barycentric1 + barycentric2, clipped at zero.
    y, x = np.indices(covered.shape)
    expected = -.5 + (x - 8) / 48 + (63.5 - y - 8) / 48
    expected_coverage = covered & (expected >= 0)
    np.testing.assert_array_equal(clipped["id"] != -1, expected_coverage)
    np.testing.assert_allclose(clipped["depth"][expected_coverage], expected[expected_coverage],
                               atol=2e-7, rtol=0)
    print("PASS singular UV, coat, anisotropy, near clipping, coplanar order and depth separation")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    comparison = commands.add_parser("compare")
    comparison.add_argument("before", type=Path)
    comparison.add_argument("after", type=Path)
    comparison.add_argument("output", type=Path)
    comparison.add_argument("--stops", type=float, default=-1)
    comparison.add_argument("--video", action="store_true")
    masks = commands.add_parser("flags")
    masks.add_argument("directory", type=Path)
    masks.add_argument("output", type=Path)
    spatial = commands.add_parser("reference")
    spatial.add_argument("reference", type=Path)
    spatial.add_argument("baseline", type=Path)
    spatial.add_argument("output", type=Path)
    basis = commands.add_parser("check-basis")
    basis.add_argument("directory", type=Path)
    extended = commands.add_parser("check-extended")
    extended.add_argument("directory", type=Path)
    for command in (comparison, masks):
        command.add_argument("--width", type=int, default=960)
        command.add_argument("--height", type=int, default=540)
    args = parser.parse_args()
    if args.command == "compare":
        compare(args.before, args.after, args.output, args.width, args.height, args.stops, args.video)
    elif args.command == "flags":
        flags(args.directory, args.output, args.width, args.height)
    elif args.command == "check-basis":
        check_basis(args.directory)
    elif args.command == "check-extended":
        check_extended(args.directory)
    else:
        reference(args.reference, args.baseline, args.output)


if __name__ == "__main__":
    main()
