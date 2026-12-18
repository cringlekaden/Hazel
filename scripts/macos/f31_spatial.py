#!/usr/bin/env python3
"""Run the shipped Metal applications using F2.2 presentation checks and verify the spatial provider."""
import argparse
import os
import re
from pathlib import Path

from f22_presentation import run_host


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("evidence", type=Path)
    parser.add_argument("--project", type=Path, required=True)
    parser.add_argument("--host", choices=("both", "Nutella", "Hazelnut"), default="both")
    parser.add_argument("--mode", choices=("timing", "profile", "capture", "motion"), default="profile")
    args = parser.parse_args()
    destination = args.evidence.resolve()
    args.project = args.project.resolve()
    for host in (("Nutella", "Hazelnut") if args.host == "both" else (args.host,)):
        for internal, output in (("native", "2560x1440"), ("1280x720", "2560x1440"),
                                 ("1920x1080", "2560x1440"), ("1920x1080", "3840x2160"),
                                 ("793x447", "1147x711"), ("native", "3840x2160"),
                                 ("1920x1080", "1280x720")):
            identity = internal == "native"
            downsample = output == "1280x720"
            for provider in (("metalfx",) if identity or downsample else ("basic", "metalfx")):
                args.evidence = destination / provider
                os.environ["HAZEL_RECONSTRUCTION"] = provider
                run_host(host, internal, output, args)
                log = args.evidence / host / f"{internal}-{output}" / "host.log"
                trace = log.read_text()
                active = "native" if identity else "basic fallback: downsampling" if downsample else provider
                if f"requested={provider} active={active}" not in trace:
                    raise RuntimeError(f"{log}: expected {active}")
                if args.mode == "profile":
                    executed = re.findall(r"role=metalfx_spatial gpu_ms=([\d.]+)", trace)
                    if any(float(value) > 0 for value in executed) != (active == "metalfx"):
                        raise RuntimeError(f"{log}: unexpected MetalFX GPU timestamps")


if __name__ == "__main__":
    main()
