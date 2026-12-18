"""Export the saved Phase 5 fixture from the installed editor and verify relocated Nutella."""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from qualify_editor_setup import extract, installation_root, private_profile, run, sandbox, verify_archive


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify_frames(log):
    rows = re.findall(r"Sprite graph draw entity=(10|20) state=(\w+) frame=(\d+) region=([0-9a-f]+)", log)
    lamp = [(state, int(frame), int(region, 16)) for entity, state, frame, region in rows if entity == "10"]
    reference = {(state, int(frame), int(region, 16)) for entity, state, frame, region in rows if entity == "20"}
    ember = [("Ember", 0, 0x101), ("Ember", 1, 0x102)]
    beacon = [("Beacon", 0, 0x103), ("Beacon", 1, 0x104)]
    if lamp[:3] != [*ember, ember[0]] or lamp[-2:] != beacon or any(row not in ember for row in lamp[:-2]):
        raise RuntimeError(f"Signal lamp drew unexpected graph frames: {lamp}")
    if reference != set(ember):
        raise RuntimeError(f"The independent reference lamp drew unexpected graph frames: {reference}")


def audit_closure(checkout, fixture, evidence):
    """Feed the canonical validator only the scene so the graph closure must be discovered."""
    with tempfile.TemporaryDirectory(prefix="audit-", dir=evidence) as directory:
        check_closure(checkout, fixture, evidence, Path(directory))


def check_closure(checkout, fixture, evidence, work):
    audit = checkout / "bin/Release-macos-arm64/SpriteAssetAudit/SpriteAssetAudit"
    shutil.copytree(fixture, work / "Signal")
    assets = work / "Signal/Assets"
    inventory = work / "inventory.txt"
    inventory.write_text("Scenes/Signal.hazel\n")
    graph = assets / "Sprite States.hsgraph"
    saved = graph.read_text()
    arguments = (str(audit), str(assets), str(inventory))

    def check(label, expected=(), failure=""):
        result = subprocess.run(arguments, cwd=checkout, capture_output=True, text=True, timeout=15)
        output = result.stdout + result.stderr
        (evidence / f"audit-{label}.log").write_text(output)
        if failure:
            if result.returncode == 0 or failure not in output:
                raise RuntimeError(f"Audit did not reject {label}: {output}")
        elif result.returncode or any("DEPENDENCY " + name not in output for name in expected):
            raise RuntimeError(f"Audit omitted graph closure: {output}")

    check("closure", ("Sprite States.hsgraph", "Sprites/Signal.hsprites", "Sprites/Signal.tga"))
    graph.unlink()
    check("missing-graph", failure="Missing/unreadable document")
    broken, count = re.subn(r'(?m)^(\s*To:) "[0-9a-f]+"$', r'\1 "00000000000000fe"', saved)
    if count != 1:
        raise RuntimeError("Expected one authored transition to test")
    graph.write_text(broken)
    check("dangling-link", failure="connect two distinct clip states")
    link = re.search(r"(?m)^  Transitions:\n(.*?)(?=^Layout:)", saved, re.S)
    if not link:
        raise RuntimeError("Expected serialized transition list")
    extra = re.sub(r'ID: "[0-9a-f]+"', 'ID: "00000000000000fd"', link[1], count=1)
    graph.write_text(saved[:link.end()] + extra + saved[link.end():])
    check("ambiguous-link", failure="Ambiguous transition")
    graph.write_text(saved.replace('ClipID: "0000000000000202"', 'ClipID: "00000000000000fc"'))
    check("missing-clip", failure="Missing/retired animation clip")
    graph.write_text(saved)
    (assets / "Sprites/Signal.tga").rename(assets / "Sprites/Moved.tga")
    check("missing-texture", failure="Signal.tga")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--packages", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--evidence", type=Path, required=True)
    parser.add_argument("--keep-installation", action="store_true",
                        help="Retain the temporary installation for manual replay")
    args = parser.parse_args()
    checkout = Path(__file__).resolve().parents[2]
    packages, evidence = args.packages.resolve(), args.evidence.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    audit_closure(checkout, args.fixture.resolve(), evidence)
    with installation_root("Hazel Graph é ", args.keep_installation) as root:
        qualify(args, checkout, packages, evidence, root)


def qualify(args, checkout, packages, evidence, root):
    (evidence / "installation.txt").write_text(str(root) + "\n")
    editor_tag = "Hazelnut-macos-arm64-Release"
    tools_tag = "HazelAuthoringTools-v1-macos-arm64-Release"
    for tag in (editor_tag, tools_tag):
        extract(packages / (tag + ".zip"), root)
    installation = root / editor_tag
    tools = root / tools_tag / "HazelAuthoringTools"
    (installation / "HazelAuthoringTools").symlink_to(tools, target_is_directory=True)
    app = installation / "Hazelnut.app"
    probe = installation / "GraphProbe.app/Contents"
    binary = probe / "MacOS/MigrationEditorSmoke"
    binary.parent.mkdir(parents=True)
    shutil.copy2(checkout / "bin/Release-macos-arm64/MigrationEditorSmoke/MigrationEditorSmoke", binary)
    (probe / "Resources").symlink_to(app / "Contents/Resources", target_is_directory=True)
    run("/usr/bin/codesign", "--force", "--sign", "-", binary, cwd=root)
    work = root / "Export work"
    work.mkdir()
    shutil.copytree(args.fixture.resolve(), work / "Signal")
    (work / "Game exports").mkdir()
    env = private_profile(work)
    env["HAZEL_TEST_GRAPH_EXPORT"] = "1"
    with (evidence / "export.log").open("w") as log:
        run("/usr/bin/sandbox-exec", "-p", sandbox(checkout, (installation, tools)), binary,
            "--installed-setup", work, "metal", cwd=work, env=env, log=log)

    package_tag = "Signal-macos-arm64-Release"
    archive = work / "Game exports" / (package_tag + ".zip")
    relocated = root / "Relocated game"
    extract(archive, relocated)
    package = relocated / package_tag
    verify_archive(package)
    player = package / "Nutella.app"
    project = player / "Contents/Resources/Project"
    if not all(list(project.rglob(pattern)) for pattern in
               ("Sprite States.hsgraph", "Signal.hsprites", "Signal.tga", "Signal.dll")):
        raise RuntimeError("The relocated archive is missing graph, sheet, texture, or script")
    executable = player / "Contents/MacOS/Nutella"
    run("/usr/bin/codesign", "--verify", "--deep", "--strict", player, cwd=relocated)
    policy = sandbox(checkout, (player,), (installation, tools, work, packages))
    for denied in (checkout / "AGENTS.md", app / "Contents/MacOS/Hazelnut", tools / "authoring-tools.json"):
        probe_result = subprocess.run(["/usr/bin/sandbox-exec", "-p", policy, "/bin/cat", str(denied)],
                                      cwd=relocated, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if probe_result.returncode == 0:
            raise RuntimeError(f"Relocated player could access {denied}")
    for backend in ('metal',):
        env = private_profile(relocated / backend)
        env["HAZEL_SPRITE_GRAPH_TRACE"] = "1"
        log_path = evidence / f"player-{backend}.log"
        with log_path.open("w") as log:
            run("/usr/bin/sandbox-exec", "-p", policy, executable, "--" + backend,
                cwd=relocated, env=env, log=log)
        verify_frames(log_path.read_text())
    (evidence / "identities.txt").write_text("".join(f"{digest(path)}  {path}\n" for path in
        (app / "Contents/MacOS/Hazelnut", binary, executable, archive)))
    print("PASS: installed export, archive closure and relocated Metal 4 sprite draw sequence")


if __name__ == "__main__":
    main()
