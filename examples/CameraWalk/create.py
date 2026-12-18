"""Create a disposable Camera Walk project from Hazel's bundled Starter 3D."""
import json
import math
import shutil
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
root = Path(sys.argv[1]).resolve()
starter = here.parent / 'Starters/Starter3D'
assets = root / 'Assets'
shutil.copytree(starter, root, ignore=shutil.ignore_patterns('bin', 'obj', '*.dll', '*.pdb', '*.lock'))
project = root / 'Starter3D.hproj'
project.write_text(project.read_text().replace('Starter 3D', 'Camera Walk').replace('Scenes/Start.', 'Scenes/Courtyard.'))
project.rename(root / 'CameraWalk.hproj')
script = assets / 'Scripts/Source/Example.cs'
if (here / 'Walk.cs').exists():
    shutil.copyfile(here / 'Walk.cs', script)

scene = ['SceneVersion: 3', 'Scene: Courtyard', 'Presentation: ' + json.dumps(dict(
    Mode='SceneReferred', Exposure=0, Background=[.27,.49,.74,1], OpaqueSamples=1,
    Bloom=dict(Enabled=True, Intensity=.055, Radius=.73))), 'Entities:']
count = 0

def entity(name, pos, scale=(1,1,1), rotation=(0,0,0), **components):
    global count
    count += 1
    scene.append(f'  - Entity: {count}')
    for key, value in dict(TagComponent=dict(Tag=name), Relationship=dict(Parent=0, Order=count-1),
                           TransformComponent=dict(Translation=pos, Rotation=rotation, Scale=scale), **components).items():
        scene.append(f'    {key}: {json.dumps(value)}')

def material(name, rgb, light=(0,0,0)):
    template = (assets/'Native/Direct_v1/Surface.hmat').read_text()
    text = template.replace('Neutral dielectric', name).replace('[0.214041144, 0.214041144, 0.214041144, 1]',
            json.dumps([*rgb,1])).replace('Emissive: [0, 0, 0]', 'Emissive: '+json.dumps(light))
    if max(light):
        template = (here.parent/'RenderingReference/Assets/Reference/Cornell_v1/Lamp.hmat').read_text()
        text = template.replace('Name: Lamp', 'Name: '+name).replace('EmissiveStrength: 14', 'EmissiveStrength: '+str(max(light)))
        text = text.replace('Emissive: [1, 1, 1]', 'Emissive: '+json.dumps([v/max(light) for v in light]))
    (assets / (name+'.hmat')).write_text(text)

def block(name, pos, size, paint, solid=False):
    entity(name, pos, size, MeshRendererComponent=dict(Version=1, Mesh='Native/Direct_v1/UnitCube.hmesh',
           Materials=[dict(Slot='0000000000000007', Material=paint+'.hmat')]))
    if solid:
        entity(name+' collision', pos, StaticCollider3DComponent=dict(HalfExtents=[s/2 for s in size],
               Layer=0, Category=1, Mask=4294967295, ShowShape=False))

for name, rgb in dict(Clay=[.78,.14,.048], Sea=[.018,.32,.35], Salt=[.88,.83,.72],
                      Slate=[.06,.095,.15], Sand=[.48,.36,.25]).items():
    material(name, rgb)
for name, light in dict(Sun=[55,36,16], Amber=[26,7,1], Ice=[2,16,34]).items():
    material(name, [0,0,0], light)

for name in ('Follow','Eyes','Dolly'):
    lens = dict(Version=1, Projection=True, FocalLengthMM=24, SensorWidthMM=36, SensorHeightMM=24,
                Aperture=4, ShutterSeconds=.015625, ISO=100, FocusDistance=5)
    camera = dict(ProjectionType=0, PerspectiveFOV=.84, PerspectiveNear=.045, PerspectiveFar=120,
                  OrthographicSize=10, OrthographicNear=-1, OrthographicFar=100, PhysicalLens=lens)
    effects = dict(Version=1, FlareStrength=.38, GhostCount=4, GhostSpacing=.37, HaloStrength=.32,
                   HaloRadius=.28, Starburst=.12, AnamorphicStreak=.32)
    entity(name, [0,2,5], rotation=[-.06,0,0], CameraComponent=dict(Camera=camera,
           Primary=name=='Follow', FixedAspectRatio=False, LensEffects=effects))

entity('Afternoon', [0,0,0], rotation=[-.82,.43,0], DirectionalLightComponent=dict(Color=[1,.93,.85], Intensity=3, Enabled=True))
block('Runner',[0,.65,0],[.66,1.3,.52],'Sea')
block('Cap',[0,1.38,0],[.72,.18,.6],'Clay')
block('Court',[0,-.14,-6],[38,.28,34],'Sand')
block('Near target',[-2,.82,-1],[.9,1.64,.9],'Clay')
block('Far target',[3,1.3,-11],[1.6,2.6,1.6],'Sea')
block('Follow wall',[2.8,1.7,2.6],[1.7,3.4,.3],'Slate',True)
# A round emissive source made entirely from the starter mesh.
for row in range(-6,7):
    width = math.sqrt(1 - (row/6.5)**2)
    block('Sun',[-5,6+row/13,-21],[width,1/13,.08],'Sun')
block('Pier',[-4.7,3,-6],[1.5,6,.8],'Salt')
block('Mast',[-2.8,3,-7],[.16,6,.18],'Slate')
block('Canopy',[1.3,5,-10],[6,1,1],'Clay')
for x in (-1.45,4.05):
    block('Support',[x,2.25,-10],[.32,4.5,.5],'Clay')
block('Horizon',[0,.95,-18],[40,1.9,.3],'Slate')
for x in (-2,3):
    z, height = (-1,1.64) if x < 0 else (-11,2.6)
    for j in range(3):
        block('Focus bands',[x,height-.25-j*.13,z],[.92 if x<0 else 1.62,.046,.92 if x<0 else 1.62],'Salt')
for x in (-8,8):
    block('Gallery',[x,1.4,-7],[2,2.8,16],'Sea')
    block('Cornice',[x,2.86,-7],[2.2,.12,16],'Salt')
    for z in range(-13,2,2):
        block('Bay',[x,1.4,z],[2.1,2.5,.15],'Slate')
block('Target scale',[-1.45,.03,-1],[.11,.06,5],'Salt')
for i in range(-4,5):
    block('Paving', [i*2,.012,-6],[.055,.02,21],'Salt')
    block('Arcade',[i*3,1.8,-15],[.6,3.6,.8],'Salt')
    block('Lintel',[i*3,3.55,-15],[3,.26,.8],'Sea')
    block('Distance mark',[i*2,.035,1],[.4,.05,.09],'Slate')
# The covered gallery has its own unobstructed sight line.
material('Ink',[.006,.009,.025])
block('Gallery wall',[50,6,-14],[70,25,.4],'Ink')
block('Ceiling',[50,8,-4],[70,.3,24],'Ink')
for x in (29,71):
    block('Wing',[x,4,-6],[1,8,22],'Ink')
block('Gallery floor',[50,-.14,-5],[44,.28,24],'Slate')
for i in range(-3,4):
    block('Beacon',[50+i*2,3+(i%2),-8],[.38,.38,.1],'Ice' if i%2 else 'Amber')
    block('Plinth',[50+i*2,.75,-8],[1.4,1.5,1.4],'Sea')
    block('Fixture',[50+i*2,2.2,-8.16],[.1,3.3,.1],'Slate')
    block('Reflector',[50+i*2,3+(i%2),-8.21],[1.0,1.0,.22],'Slate')
    block('Lane',[50+i*2,.01,-5],[.04,.02,20],'Sea')
block('Gallery post',[49,3,-2],[.55,6,.55],'Slate')
if (here / 'Walk.cs').exists():
    ui = (starter/'Assets/Scenes/Start.hazel').read_text().split('  - Entity: 4\n')[1]
    ui = ui.replace('Entity: 5\n','Entity: 1001\n').replace('Parent: 4\n','Parent: 1000\n')
    ui = ui.replace('Order: 4\n',f'Order: {count+1}\n').replace('Screen UI hint','Controls')
    ui = ui.replace('700, 40','1210, 42').replace('Size: 24','Size: 21')
    ui = ui.replace('Screen UI — edit this text in Properties','Camera Walk · Press Play')
    scene.append('  - Entity: 1000\n'+ui)
    entity('Director',[0,0,0], ScriptComponent=dict(ClassName='Starter3D.Walk'))
(assets/'Scenes/Start.hazel').unlink()
(assets/'Scenes/Courtyard.hazel').write_text('\n'.join(scene)+'\n')
