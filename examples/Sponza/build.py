"""Prepare the optional Sponza project from the original source downloads."""

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from prepare import prepare
from recipe.acquire import HERE, acquire, check, encode, intel
from recipe.gallery import author, probes, sky
from recipe.geometry import partition

ROOT = HERE.parent
REPO = ROOT.parents[1]
PRODUCTS = REPO / "bin/Release-macos-arm64"
TOOL = PRODUCTS / "HazelProject/HazelProject"


def models(files, cache, work, project):
    partition(files, work)
    for folder in work.glob("*/"):
        if folder.name.startswith(("Hall", "Silk")):
            doc = json.loads((folder / (folder.name + ".gltf")).read_text())
            for image in doc.get("images", []):
                os.link(cache / image["uri"], folder / image["uri"])
    for name in (
        "SheenChair",
        "ToyCar",
        "FlightHelmet",
        "AnisotropyBarnLamp",
        "IridescenceLamp",
        "Table",
    ):
        folder = work / name
        shutil.copytree(cache / name, folder)
        if name in ("SheenChair", "ToyCar", "FlightHelmet"):
            src = folder / (name + ".gltf")
            doc = json.loads(src.read_text())
            doc.pop("cameras", None)
            for node in doc["nodes"]:
                node.pop("camera", None)
            for image in doc["images"]:
                image["uri"] = image["uri"].removeprefix("./")
            src.write_text(json.dumps(doc))
    reference = json.loads((HERE / "models.json").read_text())
    for relative, expected in reference.items():
        name, _, path = relative.split("/", 2)
        check(
            work / name / (name + ".gltf" if path == "Source.gltf" else path), expected
        )
    for name in sorted({path.split("/")[0] for path in reference}):
        subprocess.run(
            [
                TOOL,
                "import-gltf",
                project,
                work / name / (name + ".gltf"),
                "Models/" + name,
            ],
            check=True,
        )
    prepare(project.parent, TOOL)


def build(downloads, output, cache):
    if output.exists():
        raise FileExistsError(f"Choose a new output folder: {output}")
    for tool in [TOOL, PRODUCTS / "MetalRenderer2DQuadSmoke/MetalRenderer2DQuadSmoke"]:
        if not tool.is_file():
            raise FileNotFoundError(tool)
    files = intel(downloads)
    cache.mkdir(parents=True, exist_ok=True)
    acquire(cache)
    output.parent.mkdir(parents=True, exist_ok=True)
    with (
        tempfile.TemporaryDirectory(dir=cache) as temp,
        tempfile.TemporaryDirectory(dir=output.parent) as stage,
    ):
        work = Path(temp)
        encode(files, cache, work)
        root = Path(stage) / "Sponza"
        assets = root / "Assets"
        (assets / "Scenes").mkdir(parents=True)
        for path in [
            "NOTICE.md",
            "NOTICE-Intel.txt",
            "textures.json",
            "Assets/Scripts/HazelScripts.csproj",
            "Assets/Scripts/Source/Gallery.cs",
        ]:
            (root / path).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / path, root / path)
        project = root / "Sponza.hproj"
        project.write_text((HERE / "project.txt").read_text())
        models(files, cache, work, project)
        sky(root, cache, TOOL)
        palace = json.loads(files["Hall"].read_text())
        author(assets, palace)
        probes(root, work, REPO, PRODUCTS)
        author(assets, palace)
        subprocess.run(
            [
                sys.executable,
                REPO / "scripts/hazel.py",
                "script-build",
                project,
                "--config",
                "Release",
            ],
            check=True,
            cwd=REPO,
        )
        if output.exists():
            raise FileExistsError(output)
        root.rename(output)
    print("Open", output / "Sponza.hproj")


if __name__ == "__main__":
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("downloads", type=Path)
    args.add_argument("output", type=Path)
    args.add_argument("--cache", type=Path, default=REPO / "build/sponza-inputs")
    opts = args.parse_args()
    build(opts.downloads.resolve(), opts.output.resolve(), opts.cache.resolve())
