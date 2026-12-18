#!/usr/bin/env python3
"""Observe scene-linear Pavilion reconstruction using private offline shader packages."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess

from metal_shaders import produce

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path, help="F1 Pavilion project with its authored camera tour")
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    project = args.project.resolve(strict=True)
    destination = args.destination.resolve()
    destination.mkdir(parents=True, exist_ok=False)
    resources = destination / "Resources"
    shutil.copytree(ROOT / "Hazel/Resources", resources)
    shaders = resources / "shaders"
    source = shaders / "WorldPresentation.glsl"
    presentation = source.read_text()
    output = "o_Color = vec4(display, source.a);"
    if presentation.count(output) != 1:
        raise RuntimeError("Expected one final display-color assignment")
    source.write_text(presentation.replace(output, "o_Color = texelFetch(u_World,ivec2(gl_FragCoord.xy),0);"))
    produce("Release", shaders / "metal", shaders)
    binary = ROOT / "bin/Release-macos-arm64/MetalRenderer2DQuadSmoke/MetalRenderer2DQuadSmoke"
    for lane, study in (("basic", "f32-hotspots"), ("metalfx-temporal", "f32-hotspots"), ("reference", "f32-reference")):
        folder = destination / lane
        folder.mkdir()
        env = dict(os.environ, HAZEL_REFLECTION_DIAGNOSTIC="1", HAZEL_PAVILION_STUDY=study,
                   HAZEL_RENDERING_REFERENCE_PROJECT=str(project),
                   HAZEL_RECONSTRUCTION="basic" if lane == "reference" else lane)
        with (folder / "host.log").open("w") as log:
            subprocess.run([binary, resources, folder, "--reflection-probes"], cwd=ROOT, env=env,
                           stdout=log, stderr=subprocess.STDOUT, check=True)


if __name__ == "__main__":
    main()
