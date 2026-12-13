"""Make a disposable Reach and Markers project from the accepted M4 course."""
import argparse
import math
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[2] / "build/tools/python"))
import yaml


def entity(uid, name, order, translation, rotation=(0, 0, 0), scale=(1, 1, 1), parent=0, **components):
    return dict(Entity=uid, Relationship=dict(Parent=parent, Order=order), TagComponent=dict(Tag=name),
                TransformComponent=dict(Translation=list(translation), Rotation=list(rotation), Scale=list(scale)),
                **components)


def prepare(source, project, unwired):
    shutil.copytree(source, project, ignore=shutil.ignore_patterns("Intermediates", ".DS_Store", "CharacterCourse.dll", "Makefile", "*.make"))
    assets = project / "Assets"
    (project / "CharacterCourse.hproj").unlink()
    (project / "ReachReview.hproj").write_text("""Project:
  Version: 1
  Name: Reach and Markers
  ScriptProject: ReachReview
  ScriptModulePath: Scripts/ReachReview.dll
  StartScene: ReachReview.hazel
  AssetDirectory: Assets
""")
    premake = assets / "Scripts/HazelScripts.csproj"
    premake.write_text(premake.read_text().replace("CharacterCourse", "ReachReview"))
    scripts = assets / "Scripts/Source"
    for script in scripts.glob("*.cs"):
        script.unlink()
    shutil.copy2(HERE / "ReachReview.cs", scripts)
    scene = yaml.load((assets / "CharacterCourse.hazel").read_text(), Loader=yaml.BaseLoader)
    graph = yaml.safe_load((assets / "CharacterCourse.hskgraph").read_text())
    (assets / "CharacterCourse.hazel").unlink()
    (assets / "CharacterCourse.hskgraph").unlink()
    scene["Scene"] = "Reach and Markers"
    entities = {int(item["Entity"]): item for item in scene["Entities"] if "TextComponent" not in item}
    for uid in (120, 121):
        entities[uid].pop("ScriptComponent")
        entities[uid]["CharacterControllerComponent"].update(FollowWithPrimaryCamera=False, ShowDiagnostics=False)
    entities[122]["TransformComponent"]["Translation"] = [2.32, 0, .26]
    entities[121]["TransformComponent"]["Rotation"] = [0, -.05, 0]
    mesh = entities[123]["MeshRendererComponent"]["Mesh"]
    for uid in (123, 124):
        binding = entities[uid]["MeshRendererComponent"]
        binding.pop("SkeletalGraph")
        if not unwired:
            binding["SkeletalGraph"] = "ReachReview.hskgraph"
        entities[uid]["ScriptComponent"] = dict(ClassName="ReachReview.Indicator")
    entities[1] = entity(1, "Reach camera", 0, (1.22, 1.47, 1.05), (-.23, math.pi, 0),
        CameraComponent=dict(Primary=True, FixedAspectRatio=False,
            Camera=dict(ProjectionType=0, PerspectiveFOV=1.1, PerspectiveNear=.10,
                        PerspectiveFar=80, OrthographicSize=3.4, OrthographicNear=.1, OrthographicFar=100)))
    entities[408]["TransformComponent"]["Rotation"] = [-.72, math.pi + .28, 0]
    entities[408]["DirectionalLightComponent"].update(Color=[1, .96, .88], Intensity=4.6)
    entities[601] = entity(601, "Reach target", 31, (-.46, 1.36, 2.97),
                           ScriptComponent=dict(ClassName="ReachReview.Target"))
    template = (assets / "Native/Direct_v1/Surface.hmat").read_text()
    (assets / "ReachTarget.hmat").write_text(template.replace("Neutral dielectric", "Reach target").replace(
        "[0.214041144, 0.214041144, 0.214041144, 1]", "[0.03, 0.76, 0.69, 1]").replace(
        "Emissive: [0, 0, 0]", "Emissive: [0.02, 0.95, 0.71]\n  EmissiveStrength: 1.75"))
    entities[602] = entity(602, "Target beacon", 0, (0, 0, 0), scale=(.108, .108, .108), parent=601,
        MeshRendererComponent=dict(Version=1, Mesh="Native/Direct_v1/UnitCube.hmesh",
                                   Materials=[dict(Slot="0000000000000007", Material="ReachTarget.hmat")]))
    for uid, rig, name, order, pos in (
        (621, 123, "First marker indicator", 32, (.68, .34, 2.54)),
        (622, 124, "Second marker indicator", 33, (2.72, .34, 2.54)),
    ):
        entities[uid] = entity(uid, name, order, pos, (0, math.pi, 0), (.067, .067, .067),
            TextComponent=dict(TextString=f"Rig {rig} | waiting for marker", Color=[.8, .88, 1, 1], Kerning=0, LineSpacing=0))
    siblings = {}
    for item in entities.values():
        siblings.setdefault(int(item["Relationship"]["Parent"]), []).append(item)
    for family in siblings.values():
        family.sort(key=lambda item: int(item["Relationship"]["Order"]))
        for order, item in enumerate(family):
            item["Relationship"]["Order"] = order
    scene["Entities"] = list(entities.values())
    (assets / "ReachReview.hazel").write_text(yaml.safe_dump(scene, sort_keys=False))
    if not unwired:
        graph.update(Version=4, Reach=dict(
            Joints=["node:19", "node:18", "node:17"], Space="World",
            TargetEntity=601, Target=[0, 0, 0], Pole=[-.9, 1.03, 3.36],
            Weight=1, MinAngle=8, MaxAngle=175))
        markers = dict(Version=1, Clips={graph["States"][0]["Clip"]: [dict(Name="ReachContact", Time=.5)]})
        (assets / (mesh + ".hmarkers")).write_text(yaml.safe_dump(markers, sort_keys=False))
    (assets / "ReachReview.hskgraph").write_text(yaml.safe_dump(graph, sort_keys=False))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("course", type=Path)
    parser.add_argument("project", type=Path)
    parser.add_argument("--unwired", action="store_true", help="Exercise native authoring from an unbound graph")
    args = parser.parse_args()
    prepare(args.course, args.project, args.unwired)
