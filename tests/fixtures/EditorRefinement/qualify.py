"""Run the Release editor's save/relaunch checks on an M4. Optional native captures."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
PRODUCTS = ROOT / "bin/Release-macos-arm64"
RESOURCES = PRODUCTS / "Hazelnut/Resources"


def exercise(work, captures):
    for starter, name in (("Starter3D", "Game"), ("Starter2D", "Other")):
        shutil.copytree(ROOT / "examples/Starters" / starter, work / name)
    scene = work / "Game/Assets/Scenes/Start.hazel"
    scene.write_text(scene.read_text().replace("Presentation:\n",
                     "Presentation:\n  TemporalAA: true\n  RenderScalePercent: 67\n", 1))
    (work / ".editor-refinement").touch()
    env = dict(os.environ, HAZEL_DATA=str(work / "profile"), HAZEL_RESOURCES=str(RESOURCES),
               HAZEL_DOTNET=str(RESOURCES / "Scripts/dotnet"), HAZEL_CORAL=str(RESOURCES / "Scripts"))
    for override in ("HAZEL_RECONSTRUCTION", "HAZEL_EDITOR_CAPTURE", "HAZEL_EDITOR_RECORD"):
        env.pop(override, None)

    def run(stage, api="metal"):
        env["HAZEL_TEST_REFINEMENT"] = stage
        subprocess.run([PRODUCTS / "MigrationEditorSmoke/MigrationEditorSmoke", "--installed-setup",
                        work, api], env=env, cwd=work, timeout=120, check=True)

    run("save")
    run("restore")
    run("restore", "opengl")
    run("restore")  # The fallback save must still resolve to MetalFX back on Metal.
    if captures:
        captures.mkdir(parents=True, exist_ok=True)
        frames = work / "frames"
        frames.mkdir()
        env["HAZEL_EDITOR_RECORD"] = str(frames)
        run("visual")
        for frame in frames.glob("*.ppm"):
            subprocess.run(["sips", "-s", "format", "png", frame, "--out", captures / (frame.stem + ".png")],
                           check=True, stdout=subprocess.DEVNULL)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--captures", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        exercise(Path(directory).resolve(), args.captures)
