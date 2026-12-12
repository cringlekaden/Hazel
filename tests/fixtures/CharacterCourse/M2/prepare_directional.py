"""Build a private Y Bot variant of the qualified M2 course from a converted GLB."""
import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parents[1] / "SkeletalLocomotion"))
from prepare import clips

parser = argparse.ArgumentParser(description=__doc__)
for key in ("course", "model", "helper", "output"):
    parser.add_argument(key, type=Path)
args = parser.parse_args()
shutil.copytree(args.course, args.output)
assets = args.output / "Assets"
subprocess.run([args.helper,"import-gltf",args.output / "CharacterCourse.hproj",args.model,"Characters/Directional"],check=True)
mesh, catalog = clips(args.output, "Characters/Directional")
data = args.model.read_bytes()
length, = struct.unpack_from("<I",data,12)
model = json.loads(data[20:20+length])
motion, = [i for i,n in enumerate(model["nodes"]) if n.get("name") == "CourseMotion"]
duration = max(model["accessors"][s["input"]]["max"][0] for a in model["animations"] if a["name"] == "idle" for s in a["samplers"])
samples = [("forward","walking",0,1),("backward","Happy Walk Backward-2",0,-1),
           ("left","left strafe walking",-1,0),("right","right strafe walking",1,0)]
def state(key, clip):
    return dict(ID=key,Name=key,Clip=catalog[clip],Rate=1,Start=0,Loop=True,
                Root=dict(Node=f"node:{motion}",Mode="Extract",RigToActorYaw=3.141592653589793))
stride = state("locomotion","idle")
stride["Rate"] = duration
stride["Blend2D"] = dict(Version=1,ParameterX="Side",ParameterY="Forward",
                         Points=[dict(ID=key,ClipState=key,X=x,Y=y) for key,_,x,y in samples])
def edge(key,a,b,value):
    return dict(ID=key,From=a,To=b,Priority=0,Fade=.15,Conditions=[dict(Parameter="Moving",Op="Equal",Value=value)])
graph = dict(Version=5,ID="ybot-directional",Entry="idle",
             Parameters=[dict(ID=k,Type=t,Default=0) for k,t in (("Side","Float"),("Forward","Float"),("Moving","Bool"))],
             States=[state("idle","idle"),stride,*[state(k,c) for k,c,_,_ in samples]],
             Transitions=[edge("start","idle","locomotion",1),edge("stop","locomotion","idle",0)])
(assets / "Directional.hskgraph").write_text(json.dumps(graph,indent=2))
(assets / (mesh + ".hmarkers")).write_text(json.dumps(dict(Version=1,Clips={catalog["idle"]:[dict(Name="Cycle",Time=duration*.5)]})))
scene = assets / "CharacterCourse.hazel"
course_mesh, = (assets / "Characters/Course/meshes").glob("*.hmesh")
text = scene.read_text().replace(course_mesh.relative_to(assets).as_posix(), mesh)
text = text.replace("SkeletalGraph: CharacterCourse.hskgraph","SkeletalGraph: Directional.hskgraph")
text = text.replace("      ScriptFields:\n        - Name: CompareRootMotion\n          Type: Bool\n          Data: true\n","")
text = text.replace("        - Name: InPlace\n          Type: Bool\n          Data: true\n","")
scene.write_text(text.replace("ClassName: CharacterCourse.Driver","ClassName: CharacterCourse.Directional"))
shutil.copy2(here / "Directional.cs",assets / "Scripts/Source")
