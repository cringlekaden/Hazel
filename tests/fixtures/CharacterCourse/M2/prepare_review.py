"""Add the private guided review entry to a copy of the integrated Y Bot course."""
import argparse
from pathlib import Path
import shutil

parser = argparse.ArgumentParser(description=__doc__)
for key in ("foundation","integrated","output"): parser.add_argument(key,type=Path)
args = parser.parse_args()
here = Path(__file__).parent
shutil.copytree(args.integrated,args.output)
assets = args.output / "Assets"
project = args.output / "CharacterCourse.hproj"
project.write_text(project.read_text().replace("StartScene: CharacterCourse.hazel","StartScene: Migrated.hazel"))
shutil.copyfile(args.foundation / "LegacyControl.hskgraph",assets / "Migrated.hskgraph")
scene = (args.foundation / "Assets/CharacterCourse.hazel").read_text()
scene = scene.replace("SkeletalGraph: CharacterCourse.hskgraph","SkeletalGraph: Migrated.hskgraph")
scene = scene.replace("ClassName: CharacterCourse.Driver","ClassName: CharacterCourse.ReviewIntro")
scene = scene.replace("      ScriptFields:\n        - Name: CompareRootMotion\n          Type: Bool\n          Data: true\n","")
scene = scene.replace("        - Name: InPlace\n          Type: Bool\n          Data: true\n","")
(assets / "Migrated.hazel").write_text(scene.replace("ClassName: CharacterCourse.Checkpoint","ClassName: CharacterCourse.ReviewCheckpoint"))
path = assets / "CharacterCourse.hazel"
scene = path.read_text().replace("ClassName: CharacterCourse.Checkpoint","ClassName: CharacterCourse.ReviewCheckpoint")
marker = "      ClassName: CharacterCourse.Directional"
guided = "        - Name: Guided\n          Type: Bool\n          Data: true"
scene = scene.replace(marker+"\n      ScriptFields:",marker+"\n      ScriptFields:\n"+guided)
scene = scene.replace(marker+"\n    CharacterControllerComponent:",marker+"\n      ScriptFields:\n"+guided+"\n    CharacterControllerComponent:")
# Frame both performers and the primary hand from the right. Keep physics in the original course.
scene = scene.replace("Translation: [0, 4.11999989, 8.53999996]","Translation: [2.55, 2.62, 7.25]")
scene = scene.replace("Rotation: [-0.529999971, 0, 0]","Rotation: [-0.33, 0.34, 0]")
scene = scene.replace("Translation: [3.77999997, 0, 0.200000003]","Translation: [1.9, 0, -0.2]")
scene = scene.replace("ShowDiagnostics: true","ShowDiagnostics: false").replace("ShowShape: true","ShowShape: false")
scene = scene.replace("Scale: [0.035, 0.24, 0.035]","Scale: [0.045, 0.34, 0.045]")
baton = scene.index("Tag: Hand baton")
scene = scene[:baton] + scene[baton:].replace("Material: Wall.hmat","Material: Baton.hmat",1)
material = (assets / "Wall.hmat").read_text().replace("Name: Wall","Name: Baton")
material = material.replace("[0.54, 0.231, 0.059, 1]","[0.88, 0.42, 0.04, 1]").replace("Emissive: [0, 0, 0]","Emissive: [0.3, 0.09, 0.006]")
(assets / "Baton.hmat").write_text(material)
path.write_text(scene)
for script in ("ReviewIntro.cs","Directional.cs","HandSocket.cs"):
    shutil.copy2(here / script,assets / "Scripts/Source")
