#!/usr/bin/env python3
"""Exercise the shipped player and editor. Keep capture runs separate from timing."""
import argparse
import os
from pathlib import Path
import re
import subprocess

ROOT = Path(__file__).resolve().parents[2]
CASES = (
    ("native", "1280x720"), ("native", "1920x1080"), ("native", "2560x1440"),
    ("1280x720", "2560x1440"), ("1920x1080", "2560x1440"),
    ("native", "3840x2160"), ("1920x1080", "3840x2160"),
    ("793x447", "1147x711"), ("1920x1080", "1280x720"),
)


def run_host(app, internal, output, args):
    binary = ROOT / "bin/Release-macos-arm64" / app
    case = args.evidence / app / f"{internal}-{output}"
    case.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    for name in ("HAZEL_CAPTURE_DRAWABLE_DIR", "HAZEL_CAPTURE_DRAWABLE_SEQUENCE",
                 "HAZEL_PRESENTATION_TIMING", "HAZEL_METAL_MEMORY_TRACE"):
        env.pop(name, None)
    env.update(HAZEL_RESOURCES=str(binary / "Resources"), HAZEL_DATA=str(case / "profile"),
               HAZEL_SAVE_ROOT=str(case / "save"), HAZEL_METAL_TRACE="1",
               HAZEL_INTERNAL_RESOLUTION=internal, HAZEL_OUTPUT_RESOLUTION=output)
    if args.mode == "profile":
        env.update(HAZEL_PRESENTATION_TIMING="1", HAZEL_METAL_MEMORY_TRACE="1")
    elif args.mode in ("capture", "motion"):
        env["HAZEL_CAPTURE_DRAWABLE_DIR"] = str(case / "drawables")
        if args.mode == "motion":
            env["HAZEL_CAPTURE_DRAWABLE_SEQUENCE"] = "1"
    command = [binary / app, "--metal", "--smoke-test",
               "--project" if app == "Nutella" else "--no-restore", args.project]
    if app == "Hazelnut":
        command.insert(1, "--presentation-viewport")
    log = case / "host.log"
    print(app, internal, output, flush=True)
    with log.open("w") as stream:
        subprocess.run(command, cwd=ROOT, env=env, stdout=stream, stderr=subprocess.STDOUT,
                       check=True, timeout=150)
    trace = log.read_text()
    tag = "F22_PLAYER" if app == "Nutella" else "F22_EDITOR"
    matches = set(re.findall(tag + r" scene=(\d+x\d+) (?:output|viewport)=(\d+x\d+)", trace))
    expected = (output if internal == "native" else internal, output)
    if matches != {expected} or "SMOKE PASS" not in trace:
        raise RuntimeError(f"{log}: expected {expected}, observed {matches}")
    final = re.search(r"METAL_FINAL .*completed_presented=(\d+) errors=(\d+).*"
                      r"live_attachment_generations=(\d+) pending_bytes=(\d+)", trace)
    if not final or int(final[1]) < 60 or any(map(int, final.groups()[1:])):
        raise RuntimeError(f"{log}: incomplete presentation or retirement")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("evidence", type=Path)
    parser.add_argument("--project", type=Path, default=ROOT / "examples/RenderingShowcase/RenderingShowcase.hproj")
    parser.add_argument("--host", choices=("both", "Nutella", "Hazelnut"), default="both")
    parser.add_argument("--mode", choices=("timing", "profile", "capture", "motion"), default="timing")
    args = parser.parse_args()
    args.project = args.project.resolve()
    args.evidence = args.evidence.resolve()
    for app in (("Nutella", "Hazelnut") if args.host == "both" else (args.host,)):
        for internal, output in CASES:
            run_host(app, internal, output, args)


if __name__ == "__main__":
    main()
