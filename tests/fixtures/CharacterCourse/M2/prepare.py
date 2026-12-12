"""Assemble the two-actor v5 fixture from the cooked Character Course M4 project."""
import argparse
import json
import shutil
import textwrap
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("course", type=Path)
parser.add_argument("output", type=Path)
args = parser.parse_args()
here = Path(__file__).parent
shutil.copytree(args.course, args.output)
assets = args.output / "Assets"
shutil.copyfile(assets / "CharacterCourse.hskgraph", args.output / "LegacyControl.hskgraph")
shutil.copyfile(here / "Course.hskgraph", assets / "CharacterCourse.hskgraph")
shutil.copyfile(here / "Course.cs", assets / "Scripts/Source/CharacterCourse.cs")
markers = {
    clip: [{"Name": "Step", "Time": .1}]
    for clip in ("0a3c9d99965809f045a2d13cf29c19e3c09a44f8c469bc18253270842f9e5f9c",
                 "b641993a4878d0156e5325da91463cc0327e91657832a481581538ba4d099400")
}
# Imported handles belong to the generated project, not the source model.
mesh, = (assets / "Characters/Course/meshes").glob("*.hmesh")
mesh.with_suffix(".hmesh.hmarkers").write_text(
    json.dumps({"Version": 1, "Clips": markers}, indent=2))
# The generator emits a flush-left entity list. Editor saves indent it
# and expand script fields. Normalize only these two known fixture formats.
scene_path = assets / "CharacterCourse.hazel"
header, separator, entities = scene_path.read_text().partition("Entities:\n")
if not separator:
    raise ValueError("Expected Character Course entities")
if entities.startswith("- Entity:"):
    entities = textwrap.indent(entities, "  ")
    for name in ("CompareRootMotion", "Secondary"):
        inline = "      - {Name: " + name + ", Type: Bool, Data: true}"
        expanded = f"        - Name: {name}\n          Type: Bool\n          Data: true"
        entities = entities.replace(inline, expanded)
secondary = "        - Name: Secondary"
if entities.count(secondary) != 1:
    raise ValueError("Expected one authored secondary driver")
entities = entities.replace(secondary, "        - Name: InPlace\n          Type: Bool\n          Data: true\n" + secondary)
with scene_path.open("w") as scene:
    scene.write(header + separator + entities)
    scene.write("""
  - Entity: 901
    Relationship: {Parent: 0, Order: 22}
    TagComponent: {Tag: Checkpoint}
    TransformComponent: {Translation: [0, 0.85, 2.25], Rotation: [0, 0, 0], Scale: [1, 1, 1]}
    StaticCollider3DComponent: {HalfExtents: [0.5, 0.85, 0.08], Layer: 2}
    ScriptComponent: {ClassName: CharacterCourse.Checkpoint}
""")
    scene.write("""
  - Entity: 902
    Relationship: {Parent: 0, Order: 23}
    TagComponent: {Tag: Translating platform}
    TransformComponent: {Translation: [9, 0.5, 0], Rotation: [0, 0, 0], Scale: [1, 1, 1]}
    StaticCollider3DComponent: {HalfExtents: [1.5, 0.25, 4], TranslationOffset: [1, 0, 0], TravelTicks: 60, Mask: 8}
  - Entity: 903
    Relationship: {Parent: 902, Order: 0}
    TagComponent: {Tag: Platform deck}
    TransformComponent: {Translation: [0, 0, 0], Rotation: [0, 0, 0], Scale: [3, 0.5, 8]}
    MeshRendererComponent:
      Version: 1
      Mesh: Native/Direct_v1/UnitCube.hmesh
      Materials: [{Slot: "0000000000000007", Material: Deck.hmat}]
""")
    scene.write("""
  - Entity: 904
    Relationship: {Parent: 0, Order: 24}
    TagComponent: {Tag: Cargo}
    TransformComponent: {Translation: [-2, 1.5, 3], Rotation: [0, 0, 0], Scale: [1, 1, 1]}
    StaticCollider3DComponent: {Motion: 2, HalfExtents: [0.2, 0.2, 0.2], Mass: 2, Friction: 0.6, Restitution: 0, LinearDamping: 0.03, AngularDamping: 0.05, GravityFactor: 1, AllowSleep: true, StartAwake: false, Category: 64, Mask: 160}
    ScriptComponent: {ClassName: CharacterCourse.Cargo}
  - Entity: 905
    Relationship: {Parent: 904, Order: 0}
    TagComponent: {Tag: Cargo crate}
    TransformComponent: {Translation: [0, 0, 0], Rotation: [0, 0, 0], Scale: [0.4, 0.4, 0.4]}
    MeshRendererComponent:
      Version: 1
      Mesh: Native/Direct_v1/UnitCube.hmesh
      Materials: [{Slot: "0000000000000007", Material: Deck.hmat}]
  - Entity: 906
    Relationship: {Parent: 0, Order: 25}
    TagComponent: {Tag: Cargo landing pad}
    TransformComponent: {Translation: [-2, 0.05, 3], Rotation: [0, 0, 0], Scale: [1, 1, 1]}
    StaticCollider3DComponent: {HalfExtents: [1, 0.05, 1], Category: 32, Mask: 64, ShowShape: true}
    ScriptComponent: {ClassName: CharacterCourse.CargoPad}
  - Entity: 907
    Relationship: {Parent: 0, Order: 26}
    TagComponent: {Tag: Cargo delivery zone}
    TransformComponent: {Translation: [-2, 0.3, 3], Rotation: [0, 0, 0], Scale: [1, 1, 1]}
    StaticCollider3DComponent: {Layer: 2, HalfExtents: [1, 0.2, 1], Category: 128, Mask: 64}
    ScriptComponent: {ClassName: CharacterCourse.CargoZone}
""")
with (args.output / "CharacterCourse.hproj").open("a") as project:
    project.write("  CollisionLayers: [Static, Platform, Dynamic, Character, Sensor, LandingPad, Cargo, DeliveryZone]\n")
