#!/usr/bin/env python3
"""Cook the six matched Quaternius takes and assemble a disposable review project."""
import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE.parent / "SkeletalLocomotion"))
from prepare import clips
from root_motion import LOOP_SPEEDS, MOTION_TAKES, add_trajectories

TAKES = {
    "Idle": "Idle_Loop", "Walk": "Walk_Loop", "Run": "Jog_Fwd_Loop",
    "Jump": "Jump_Start", "Fall": "Jump_Loop", "Land": "Jump_Land",
}
SOURCE_SHA256 = {
    ".gltf": "0ff075c7ad6855c5c2c37a171592ee8f0d6ab2f58259e2be77a9b63dd8027765",
    ".bin": "6e65377d81558333c4093dbb144a48fd19019343d82b1a3a7992a98ec0e0543c",
}
CUBE = "Native/Direct_v1/UnitCube.hmesh"


def prepare_model(source, project, helper, root_motion):
    for extension, expected in SOURCE_SHA256.items():
        actual = hashlib.sha256(source.with_suffix(extension).read_bytes()).hexdigest()
        if actual != expected:
            raise ValueError(f"Unexpected Quaternius input digest for {extension}: {actual}")
    document = json.loads(source.read_text())
    takes = {take["name"]: take for take in document["animations"]}
    document["animations"] = [takes[name] for name in TAKES.values()]
    with tempfile.TemporaryDirectory(prefix="hazel-character-source-") as staging:
        staging = Path(staging)
        selected = staging / "Character.gltf"
        if root_motion:
            root = add_trajectories(source, document, staging)
        else:
            root = None
            shutil.copy2(source.with_suffix(".bin"), staging / document["buffers"][0]["uri"])
        selected.write_text(json.dumps(document, separators=(",", ":")))
        subprocess.run([helper, "import-gltf", project / "CharacterCourse.hproj",
                        selected, "Characters/Course"], check=True)
        return root


def entity(uid, name, order, translation, rotation=(0, 0, 0), scale=(1, 1, 1), parent=0):
    return f"""- Entity: {uid}
  Relationship: {{Parent: {parent}, Order: {order}}}
  TagComponent: {{Tag: "{name}"}}
  TransformComponent:
    Translation: {list(translation)}
    Rotation: {list(rotation)}
    Scale: {list(scale)}
"""


def material_mesh(mesh, material=None):
    result = f"  MeshRendererComponent:\n    Version: 1\n    Mesh: {mesh}\n"
    if material:
        result += f"    Materials: [{{Slot: '0000000000000007', Material: {material}}}]\n"
    else:
        result += "    Materials: []\n"
    return result


def visuals(assets, order):
    shutil.copytree(ROOT / "examples/RenderingReference/Assets/Native/Direct_v1", assets / "Native/Direct_v1")
    template = (assets / "Native/Direct_v1/Surface.hmat").read_text()
    for name, color in {
        "Deck": [.055, .098, .145, 1], "Wall": [.54, .231, .059, 1],
        "Step": [.06, .35, .23, 1], "Blocked": [.38, .075, .08, 1],
        "Landing": [.078, .235, .37, 1], "Post": [.32, .17, .065, 1],
    }.items():
        (assets / f"{name}.hmat").write_text(template.replace("Neutral dielectric", name).replace(
            "[0.214041144, 0.214041144, 0.214041144, 1]", str(color)))
    scene = ""
    for uid, collider, name, offset, size, authored_order in (
            (401, 100, "Deck", (0, 0, 0), (13.4, .4, 10.7), 0),
            (402, 101, "Wall", (0, 0, 0), (2.2, 1.7, .32), 0),
            (403, 102, "Step", (0, 0, 0), (2, .2, 1.24), 0),
            (404, 103, "Blocked", (0, 0, 0), (2, .54, 1.24), 0),
            (405, 106, "Landing", (0, 0, 0), (13.4, .44, 3.4), 0),
            (406, 110, "Post", (0, 0, 0), (.26, 2, .26), 0),
            (407, 111, "Post", (0, 0, 0), (.26, 2, .26), 0),
    ):
        scene += entity(uid, name, authored_order, offset, scale=size, parent=collider)
        scene += material_mesh(CUBE, f"{name}.hmat")
    scene += entity(408, "Course key", order, (0, 3, 0), (-.95, -.45, 0))
    scene += "  DirectionalLightComponent: {Color: [1, 0.9, 0.78], Intensity: 3, Enabled: true}\n"
    return scene


def assemble(assets, root):
    mesh, identities = clips(assets.parent, "Characters/Course")
    graph = {"Version": 2, "AirFade": .067, "Entry": 0, "Speed": 0, "States": [], "Transitions": []}
    for state, animation in TAKES.items():
        graph["States"].append(dict(Name=state, Clip=identities[MOTION_TAKES.get(state, animation) if root else animation], Rate=1, Start=0,
                                    Loop=state not in {"Jump", "Land"}))
    if root:
        graph["Version"] = 3
        root_settings = dict(Node=root, Mode="Extract", RigToActorYaw=3.141592653589793)
        for index, (state, speed, original) in enumerate(
                (("Walk", 1.35, "Walk_Loop"), ("Run", 3.5, "Jog_Fwd_Loop")), 1):
            graph["States"][index].update(Clip=identities[MOTION_TAKES[state]],
                                          Rate=speed / LOOP_SPEEDS[original], Root=root_settings)
        for state in ("Turn Left", "Turn Right"):
            graph["States"].append(dict(Name=state, Clip=identities[MOTION_TAKES[state]], Rate=1, Start=0,
                                        Loop=False, Root=root_settings))
    for src, dst, priority, at_least, threshold, fade in (
            (0, 2, 0, True, 2.2, .14), (0, 1, 1, True, .25, .14),
            (1, 0, 0, False, .25, .15), (1, 2, 1, True, 2.2, .16),
            (2, 0, 0, False, .25, .15), (2, 1, 1, False, 2.2, .16)):
        graph["Transitions"].append(dict(From=src, To=dst, Priority=priority,
                                         AtLeast=at_least, Threshold=threshold, Fade=fade))
    (assets / "CharacterCourse.hskgraph").write_text(json.dumps(graph, indent=2) + "\n")

    scene = (HERE.parent / "CapsuleCourse/Assets/CapsuleCourse.hazel").read_text()
    scene = scene.replace("Scene: Capsule Course", "Scene: Character Course").replace("Mode: DisplayReferred", "Mode: SceneReferred\n  Exposure: 0\n  TemporalAA: false")
    scene = re.sub(r"(?ms)^- Entity: 1\n.*?(?=^- Entity:)", "", scene)
    scene = re.sub(r"(?ms)^- Entity: 120\n.*?(?=^- Entity:)", "", scene)
    scene += entity(1, "Follow camera", 0, (0, 4.12, 8.54), (-.53, 0, 0))
    scene += """  CameraComponent:
    Primary: true
    FixedAspectRatio: false
    Camera: {ProjectionType: 0, PerspectiveFOV: 0.83, PerspectiveNear: 0.10, PerspectiveFar: 80, OrthographicSize: 13.6, OrthographicNear: 0.1, OrthographicFar: 100}
"""
    scene += visuals(assets, 21)
    scene += entity(120, "Player", 11, (0, 0, 3.24))
    scene += """  CharacterControllerComponent: {FollowWithPrimaryCamera: true, ShowDiagnostics: true}
  ScriptComponent:
    ClassName: CharacterCourse.Driver
"""
    if root:
        scene += "    ScriptFields:\n    - {Name: CompareRootMotion, Type: Bool, Data: true}\n"
    scene += entity(123, "Player rig", 0, (0, 0, 0), (0, 3.14159265, 0), parent=120)
    scene += material_mesh(mesh) + "    SkeletalGraph: CharacterCourse.hskgraph\n"
    scene += entity(121, "Second player", 0, (-1.05, 0, 2.8), (0, -.42, 0), parent=122)
    scene += """  CharacterControllerComponent: {}
  ScriptComponent:
    ClassName: CharacterCourse.Driver
    ScriptFields:
    - {Name: Secondary, Type: Bool, Data: true}
"""
    scene += entity(124, "Second player rig", 0, (0, 0, 0), (0, 3.14159265, 0), parent=121)
    scene += material_mesh(mesh) + "    SkeletalGraph: CharacterCourse.hskgraph\n"
    scene += entity(122, "Second player rigid parent", 20, (3.78, 0, .2), (0, .42, 0))
    (assets / "CharacterCourse.hazel").write_text(scene)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Pinned AnimationLibrary_Godot_Standard.gltf with companion .bin")
    parser.add_argument("project", type=Path, help="New destination directory")
    parser.add_argument("helper", type=Path, help="Built HazelProject executable")
    parser.add_argument("--root-motion", action="store_true", help="Assemble the Milestone 4 comparison")
    args = parser.parse_args()
    project = args.project.resolve()
    project.mkdir(parents=True)
    assets = project / "Assets"
    (assets / "Scripts/Source").mkdir(parents=True)
    fixture = (HERE.parent / "CapsuleCourse/CapsuleCourse.hproj").read_text()
    (project / "CharacterCourse.hproj").write_text(fixture.replace("Capsule Course", "Character Course")
                                                           .replace("CapsuleCourse", "CharacterCourse"))
    shutil.copy2(HERE / "CharacterCourse.cs", assets / "Scripts/Source")
    premake = ROOT / "Hazel/Resources/Templates/HazelScripts.csproj"
    (assets / "Scripts/HazelScripts.csproj").write_text(premake.read_text().replace("@IDENTIFIER@", "CharacterCourse"))
    root = prepare_model(args.source, project, args.helper.resolve(), args.root_motion)
    if root:
        shutil.copy2(args.source.parent / "LICENSE", assets / "Quaternius-LICENSE.txt")
    assemble(assets, root)


if __name__ == "__main__":
    main()
