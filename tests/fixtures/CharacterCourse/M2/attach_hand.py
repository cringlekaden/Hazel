"""Add an authored Y Bot hand socket to a disposable directional course."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import shutil

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("course",type=Path)
parser.add_argument("source",type=Path)
parser.add_argument("--reach",action="store_true")
args = parser.parse_args()
assets = args.course / "Assets"
source = args.source.read_bytes()
doc = json.loads(source[20:20+struct.unpack_from("<I",source,12)[0]])
joint, = [i for i,n in enumerate(doc["nodes"]) if n.get("name") == "mixamorig:RightHand"]
manifest = (assets / "Characters/Directional/Import.himport").read_text()
geometry = (assets / re.search(r"Geometry: (\S+\.hgeom)",manifest)[1]).read_bytes()
base = struct.unpack_from("<Q",geometry,40)[0] + 48*struct.unpack_from("<I",geometry,56)[0]
version = geometry[base:base+8]
if version not in (b"HZSLIB01", b"HZSLIB02"): raise ValueError("Expected a cooked clip library")
clip = base + (80 if version == b"HZSLIB02" else 48)
if geometry[clip:clip+8] != b"HZSKEL02": raise ValueError("Expected version 2 skeletal clip")
joints, _, name = struct.unpack_from("<III",geometry,clip+20)
size = clip + 32 + name + 68*joints
length, = struct.unpack_from("<I",geometry,size)
fingerprint = hashlib.sha256(geometry[size+4:size+4+length]).hexdigest()
scene = assets / "CharacterCourse.hazel"
text = scene.read_text()
if "  - Entity: 9901" in text: raise ValueError("Hand socket already exists")
scene.write_text(text + f"""
  - Entity: 9901
    Relationship: {{Parent: 123, Order: 0}}
    TagComponent: {{Tag: Right hand socket}}
    ScriptComponent: {{ClassName: CharacterCourse.HandSocket}}
    JointAttachmentComponent: {{Version: 1, Rig: '{fingerprint}', Joint: 'node:{joint}'}}
    TransformComponent: {{Translation: [0, 0.045, 0], Rotation: [0, 0, 0], Scale: [1, 1, 1]}}
  - Entity: 9902
    Relationship: {{Parent: 9901, Order: 0}}
    TagComponent: {{Tag: Hand baton}}
    TransformComponent: {{Translation: [0, 0.05, 0], Rotation: [0, 0, 0], Scale: [0.035, 0.24, 0.035]}}
    MeshRendererComponent:
      Version: 1
      Mesh: Native/Direct_v1/UnitCube.hmesh
      Materials: [{{Slot: '0000000000000007', Material: Wall.hmat}}]
""")
shutil.copy2(Path(__file__).with_name("HandSocket.cs"),assets / "Scripts/Source")
print("Hand attachment",fingerprint,joint)

if args.reach:
    path = assets / "Directional.hskgraph"
    graph = json.loads(path.read_text())
    def key(name):
        index, = [i for i,n in enumerate(doc["nodes"]) if n.get("name") == name]
        return f"node:{index}"
    graph["Reach"] = dict(Joints=[key("mixamorig:"+part) for part in ("RightArm","RightForeArm","RightHand")],
                          Space="Model", TargetEntity=0, Target=[-.28,1.24,.27], Pole=[-.72,1.15,-.12],
                          MinAngle=8, MaxAngle=170, Weight=1)
    path.write_text(json.dumps(graph,indent=2))
