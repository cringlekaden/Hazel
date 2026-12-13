"""Drive two Release Metal Hazelnut processes against a fresh copy of Surveyor fixture."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

from check import inventory


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path, help="a new run directory")
    run = parser.parse_args().destination.resolve()
    run.mkdir(parents=True, exist_ok=False)
    root = Path(__file__).resolve().parents[3]
    project = run / "Surveyor"
    shutil.copytree(root / "tests/fixtures/AssetRelocation/Surveyor", project)
    (run / ".relocation-fixture").touch()
    (run / "export").mkdir()
    subprocess.run([sys.executable, root / "scripts/hazel.py", "script-build",
                    project / "Surveyor.hproj", "--config", "Release"], check=True)
    products = root / "bin/Release-macos-arm64"
    resources = products / "Hazelnut"
    env = dict(os.environ, HAZEL_TEST_ASSET_RELOCATION="1", HAZEL_DATA=str(run / "profile"),
               HAZEL_SAVE_ROOT=str(run / "saves"), HAZEL_RESOURCES=str(resources / "Resources"),
               HAZEL_DOTNET=str(resources / "Resources/Scripts/dotnet"),
               HAZEL_CORAL=str(resources / "Resources/Scripts"))
    binary = products / "MigrationEditorSmoke/MigrationEditorSmoke"
    shutil.copy2(products / "HazelProject/HazelProject", binary.parent / "HazelProject")
    args = [binary, "--installed-setup", project, "metal"]
    subprocess.run(args, env=env, check=True)
    accepted = inventory(project)
    failure = subprocess.run([products / "MigrationSceneFoundationSmoke/MigrationSceneFoundationSmoke",
                              "--relocate", project / "Surveyor.hproj",
                              "Surveyor/Field suit.hprefab", "Surveyor/Interrupted.hprefab"],
                             env=dict(env, HAZEL_TEST_RELOCATION_FAILURE="exit-publication"))
    if failure.returncode != 86:
        raise RuntimeError(f"Crash control exited {failure.returncode}, expected 86")
    # The editor checks the accepted digest at startup, before modifying its source.
    import json
    (run / "accepted.json").write_text(json.dumps(accepted, sort_keys=True))
    subprocess.run(args, env=dict(env, HAZEL_TEST_RELOCATION_REOPEN="1"), check=True)


if __name__ == "__main__":
    main()
