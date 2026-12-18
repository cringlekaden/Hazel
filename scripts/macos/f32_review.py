#!/usr/bin/env python3
"""Capture fixed-step Pavilion reconstruction comparisons in a private project copy."""
import argparse
import csv
import os
from pathlib import Path
import re
import shutil
import subprocess

from f22_presentation import ROOT
from f31_pavilion import scratch_directory

SHOTS = {"arrival": (0, 1350, 350), "exhibit": (4, 1320, 540), "helmet": (6, 1000, 310),
         "tour": (0, 1060, 440)}
MODES = {"native-off": ("native", "basic", False), "native-taa": ("native", "basic", True),
         "basic-off": ("1280x720", "basic", False), "basic-taa": ("1280x720", "basic", True),
         "spatial-off": ("1280x720", "metalfx", False), "spatial-taa": ("1280x720", "metalfx", True),
         "temporal": ("1280x720", "metalfx-temporal", False),
         "native-temporal": ("native", "metalfx-temporal", False)}


def capture(args, project, shot, mode):
    import numpy as np
    from PIL import Image

    internal, provider, taa = MODES[mode]
    camera, x, y = SHOTS[shot]
    source = (project / "Assets/Scenes/Pavilion.hazel").read_text().replace("Mode: Automatic", "Mode: ManualPhysical")
    indices = iter(range(source.count("    Primary: ")))
    source = re.sub(r"^    Primary: (true|false)$", lambda _: "    Primary: " + str(next(indices) == camera).lower(),
                    source, flags=re.M)
    if not taa:
        source = source.replace("TemporalAA: true", "TemporalAA: false")
    (project / "Assets/Scenes/F32-review.hazel").write_text(source)
    config = (project / args.project.name).read_text()
    config = re.sub(r"^  CameraTour:.*\n", "", config, flags=re.M)
    if shot == "tour":
        config = config.replace("  StartScene:", "  CameraTour: Pavilion/NightFlight-Cinematic.hcam\n  StartScene:")
    descriptor = project / "F32-review.hproj"
    descriptor.write_text(config.replace("Scenes/Pavilion.hazel", "Scenes/F32-review.hazel"))
    out = args.destination / shot / mode
    out.mkdir(parents=True, exist_ok=True)
    raw = project.parent / f"{shot}-{mode}"
    if raw.exists():
        raise ValueError(f"Capture already exists at {raw}")
    binary = ROOT / "bin/Release-macos-arm64/Nutella"
    env = dict(os.environ, HAZEL_RESOURCES=str(binary / "Resources"), HAZEL_DATA=str(project.parent / "profile"),
               HAZEL_CAPTURE_DRAWABLE_DIR=str(raw), HAZEL_CAPTURE_DRAWABLE_SEQUENCE="1",
               HAZEL_CAPTURE_TEMPORAL_CYCLES="1", HAZEL_SAVE_ROOT=str(project.parent / "save"),
               HAZEL_METAL_TRACE="1", HAZEL_INTERNAL_RESOLUTION=internal,
               HAZEL_OUTPUT_RESOLUTION="2560x1440", HAZEL_RECONSTRUCTION=provider)
    with (out / "host.log").open("w") as log:
        subprocess.run([binary / "Nutella", "--metal", "--smoke-test", "--project", descriptor], cwd=ROOT,
                       env=env, stdout=log, stderr=subprocess.STDOUT, timeout=240, check=True)
    log = (out / "host.log").read_text()
    active = "native" if internal == "native" and provider == "basic" else provider
    if f"requested={provider} active={active}" not in log or "SMOKE PASS" not in log:
        raise ValueError(f"Unexpected renderer in {out}")
    frames = [next(raw.glob(f"{i}-*.bgra")) for i in range(65, 193)]
    crop_series = []
    command = [args.ffmpeg, "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "bgra",
               "-s", "2560x1440", "-framerate", "30", "-i", "-", "-c:v", "libx264", "-crf", "16",
               "-threads", "4", "-preset", "veryfast", "-pix_fmt", "yuv420p", str(out / "full.mp4")]
    with subprocess.Popen(command, stdin=subprocess.PIPE) as film:
        for i, path in enumerate(frames):
            data = path.read_bytes()
            image = np.frombuffer(data, np.uint8).reshape(1440, 2560, 4)
            crop = image[y:y+270, x:x+480, 2::-1].copy()
            crop_series.append(crop)
            if i == 64:
                Image.fromarray(image[:, :, 2::-1]).save(out / "full.png")
                Image.fromarray(crop).resize((960, 540), Image.Resampling.NEAREST).save(out / "crop.png")
            film.stdin.write(data)
        film.stdin.close()
        if film.wait():
            raise RuntimeError("Movie encode failed")
    series = np.asarray(crop_series)
    if args.keep_scratch:
        np.savez_compressed(raw / "crop-lossless.npz", rgb=series)
    # Decode the common display transfer before computing display-linear temporal variation.
    codes = np.arange(256) / 255.
    lut = np.where(codes <= .04045, codes/12.92, ((codes+.055)/1.055)**2.4).astype(np.float32)
    luma = sum(lut[series[..., c]] * w for c, w in enumerate((.2126, .7152, .0722)))
    sigma = luma.std(axis=0)
    Image.fromarray(np.uint8(np.clip(sigma * 1020, 0, 255))).save(out / "sigma-x4.png")
    with (out / "metrics.csv").open("w") as f:
        writer = csv.writer(f)
        writer.writerow(("shot","mode","frames","x","y","mean_luma","mean_variance","mean_sigma",
                         "p99_sigma","mean_abs_delta","luma_gradient","bright_excursion_frequency"))
        writer.writerow((shot,mode,len(frames),x,y,luma.mean(),np.mean(sigma**2),sigma.mean(),
                         np.percentile(sigma,99),np.abs(np.diff(luma,axis=0)).mean(),
                         np.abs(np.diff(luma.mean(axis=0),axis=1)).mean(),(luma > luma.mean(axis=0)+.1).mean()))
    if not args.keep_scratch:
        shutil.rmtree(raw)
    print(shot, mode, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--project", type=Path, required=True)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    parser.add_argument("--shots", nargs="+", choices=SHOTS, default=list(SHOTS))
    parser.add_argument("--modes", nargs="+", choices=MODES, default=list(MODES))
    parser.add_argument("--keep-scratch", action="store_true", help="Keep the project, profile and raw frames for investigation")
    args = parser.parse_args()
    args.destination = args.destination.resolve()
    args.destination.mkdir(parents=True, exist_ok=True)
    with scratch_directory(args.destination.resolve(), args.keep_scratch) as scratch:
        review(args, Path(scratch))


def review(args, scratch):
    project = scratch / "project"
    if not project.exists():
        subprocess.run(["cp","-cR",str(args.project.resolve().parent),str(project)],check=True)
    for shot in args.shots:
        for mode in args.modes:
            capture(args, project, shot, mode)


if __name__ == "__main__":
    main()
