#!/usr/bin/env python3
"""Capture matched fixed-step Pavilion frames from the production player into a private project copy."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
from contextlib import nullcontext

from f22_presentation import ROOT


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--project", type=Path, default=ROOT / "examples/RenderingShowcase/RenderingShowcase.hproj")
    parser.add_argument("--shot", choices=("arrival", "exhibit", "helmet", "helmet-detail", "tour"), required=True)
    parser.add_argument("--taa", choices=("on", "off"), default="on")
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--keep-scratch", action="store_true", help="Keep the project, profile and raw frames for investigation")
    args = parser.parse_args()
    destination = args.destination.resolve()
    destination.mkdir(parents=True, exist_ok=True)
    with scratch_directory(args.destination.resolve(), args.keep_scratch) as scratch:
        review(args, Path(scratch))


def scratch_directory(parent, keep):
    if keep:
        path = tempfile.mkdtemp(dir=parent, prefix="capture-")
        print(f"Retaining {path}", flush=True)
        return nullcontext(path)
    return tempfile.TemporaryDirectory(dir=parent, prefix="capture-")


def review(args, scratch):
    destination = args.destination.resolve()
    project = args.project.resolve()
    private = scratch / "project"
    if not private.exists():
        subprocess.run(["cp", "-cR", project.parent, private], check=True)
    original = (private / project.name).read_text()
    scene_path = private / "Assets/Scenes/Pavilion.hazel"
    scene = scene_path.read_text().replace("Mode: Automatic", "Mode: ManualPhysical")
    camera = {"arrival": 0, "exhibit": 4, "helmet": 6, "helmet-detail": 6, "tour": 0}[args.shot]
    flags = iter(range(scene.count("    Primary: ")))
    scene = re.sub(r"^    Primary: (?:true|false)$",
                   lambda _: "    Primary: " + str(next(flags) == camera).lower(), scene, flags=re.M)
    if args.shot == "helmet-detail":
        scene = scene.replace("CompensationStops: -0.28", "CompensationStops: -4")
    if args.taa == "off":
        scene = scene.replace("TemporalAA: true", "TemporalAA: false")
    (scene_path.parent / "F31-review.hazel").write_text(scene)
    description = re.sub(r"^  CameraTour:.*\n", "", original, flags=re.M)
    description = description.replace("StartScene: Scenes/Pavilion.hazel",
                                      "StartScene: Scenes/F31-review.hazel")
    if args.shot == "tour":
        description = description.replace("  StartScene:", "  CameraTour: Pavilion/NightFlight-Cinematic.hcam\n  StartScene:")
    descriptor = private / "F31-review.hproj"
    descriptor.write_text(description)
    binary = ROOT / "bin/Release-macos-arm64/Nutella"
    for mode in ("native", "basic", "metalfx"):
        name = f"{args.shot}-taa{int(args.taa == 'on')}-{mode}"
        raw = scratch / (name + "-capture")
        raw.mkdir(exist_ok=True)
        if any(raw.glob("*.bgra")):
            raise RuntimeError(f"{raw} contains an earlier capture. Choose a fresh destination.")
        env = dict(os.environ, HAZEL_RESOURCES=str(binary / "Resources"), HAZEL_DATA=str(scratch / "profile"),
                   HAZEL_SAVE_ROOT=str(scratch / "save"), HAZEL_CAPTURE_DRAWABLE_DIR=str(raw),
                   HAZEL_CAPTURE_DRAWABLE_SEQUENCE="1", HAZEL_METAL_TRACE="1", HAZEL_OUTPUT_RESOLUTION="2560x1440",
                   HAZEL_INTERNAL_RESOLUTION="native" if mode == "native" else "1280x720",
                   HAZEL_RECONSTRUCTION="metalfx" if mode == "metalfx" else "basic")
        with (destination / (name + ".log")).open("w") as log:
            subprocess.run([binary / "Nutella", "--metal", "--smoke-test", "--project", descriptor],
                           cwd=ROOT, env=env, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=180)
        log = (destination / (name + ".log")).read_text()
        if "SMOKE PASS" not in log or f"active={mode}" not in log:
            raise RuntimeError(f"{name}: requested capture did not execute")
        frames = [next(raw.glob(f"{n}-*.bgra")) for n in range(16, 56)]
        command = [args.ffmpeg, "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "bgra",
                   "-s", "2560x1440", "-framerate", "30"]
        subprocess.run([*command, "-i", frames[24], "-frames:v", "1", destination / (name + ".png")], check=True)
        with subprocess.Popen([*command, "-i", "-", "-c:v", "libx264", "-crf", "15", "-preset", "veryfast",
                               "-pix_fmt", "yuv420p", destination / (name + ".mp4")], stdin=subprocess.PIPE) as movie:
            for frame in frames:
                with frame.open("rb") as source:
                    shutil.copyfileobj(source, movie.stdin)
            movie.stdin.close()
            if movie.wait():
                raise RuntimeError(f"{name}: video encode failed")
        if not args.keep_scratch:
            shutil.rmtree(raw)


if __name__ == "__main__":
    main()
