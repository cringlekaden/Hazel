#!/usr/bin/env python3
"""Capture native sphere halo diagnostics from a frozen rendering reference."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import hazel as hz
from internal.testing.projects import snapshot


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", choices=("Debug", "Release"), required=True)
    parser.add_argument("--resources", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--workspace", type=Path, help="Existing generated Reflection Study descriptor")
    args = parser.parse_args()
    root = args.output.resolve()
    root.mkdir(parents=True, exist_ok=True)
    if any(root.iterdir()):
        raise RuntimeError("Use an empty evidence directory")
    project = snapshot("RenderingReference", root / "Reference", "RenderingReference.hproj")
    resources = args.resources.resolve()
    env = {key: value for key, value in os.environ.items()
           if not key.startswith(("HAZEL_", "MTL_", "DYLD_"))}
    env.update(HAZEL_RESOURCES=str(resources), DYLD_LIBRARY_PATH=str(hz.mono_prefix() / "lib"),
               HAZEL_METAL_TRACE="1", MTL_DEBUG_LAYER="1", MTL_SHADER_VALIDATION="1")
    for backend, target in (("metal", "MetalRenderer2DQuadSmoke"), ("opengl", "MigrationRenderer2DSmoke")):
        binary = hz.binaries(args.config) / target / target
        folder = root / backend
        folder.mkdir()
        cases = [("sphere", "--renderer3d-parity", {"HAZEL_SPHERE_HALO_PROJECT": str(project)})]
        if args.workspace:
            pose = hz.ROOT / "docs/design/evidence/NearFieldProbeSpheres_v1/close-orbit.yaml"
            cases.append(("workspace", "--reflection-probes", {
                "HAZEL_RENDERING_REFERENCE_PROJECT": str(args.workspace.resolve()),
                "HAZEL_REFLECTION_WORKSPACE": str(pose), "HAZEL_HALO_STUDY_GAIN": "0.1"}))
        for name, option, overrides in cases:
            output = folder / name
            outputs = [output / "constant-bright-hdr.bin", output / "material-occlusion-specular.bin"]
            if name == "workspace":
                outputs = [output / "original-environment.bin", output / "matched-environment.bin"]
            arguments = [resources, output, option] if backend == "metal" else [option, output]
            with (folder / (name + ".log")).open("w") as log:
                subprocess.run(list(map(str, [binary, *arguments])), cwd=hz.ROOT,
                               env={**env, **overrides, "HAZEL_DATA": str(folder / "profile")},
                               stdout=log, stderr=subprocess.STDOUT, timeout=240, check=True)
            if not all(path.is_file() for path in outputs):
                raise RuntimeError(f"Incomplete {backend} {name} diagnostic")
            print(f"PASS {args.config} {backend} {name} diagnostics")


if __name__ == "__main__":
    main()
