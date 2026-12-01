#!/usr/bin/env python3
"""Compose the Pavilion's automotive wing, materials displays and light lab."""
from collections import defaultdict
from copy import deepcopy
from math import dist, pi
from pathlib import Path
import argparse
import subprocess
import tempfile

from author_material_annex import load, material
from author_pavilion import ASSETS, PROJECT, Architecture, add, orient, vector, write

ROOT = Path('Exhibitions')
CUBE = 'Native/Direct_v1/UnitCube.hmesh'
SPHERE = 'Reference/Direct_v1/Sphere.hmesh'
CAR_ORIGIN = (16, 0, 1)
LAB_ORIGIN = (27.5, 0, 1)


class Room:
    def __init__(self):
        self.entities = []
        self.orders = defaultdict(int)

    def entity(self, name, position=(0, 0, 0), rotation=(0, 0, 0),
               scale=(1, 1, 1), parent=0, **components):
        identity = len(self.entities) + 1
        self.entities.append(dict(Entity=identity, Relationship=dict(Parent=parent, Order=self.orders[parent]),
                                  TagComponent=dict(Tag=name), TransformComponent=dict(
                                      Translation=vector(position), Rotation=vector(rotation), Scale=vector(scale)),
                                  **components))
        self.orders[parent] += 1
        return identity

    def model(self, name, prefab, position=(0, 0, 0), rotation=(0, 0, 0), scale=1,
              exclude=(), replacements=None):
        root = self.entity(name, position, rotation, (scale,)*3)
        ids = {0: root}
        for entry in load(ASSETS / prefab)['Entities']:
            tag = entry['TagComponent']['Tag']
            if tag in exclude:
                continue
            relationship = entry['Relationship']
            transform = entry['TransformComponent']
            mesh = entry.get('MeshRendererComponent')
            if mesh and replacements:
                for slot in load(ASSETS / mesh['Mesh'])['Mesh']['Slots']:
                    if slot['Material'] in replacements:
                        mesh['Materials'].append(dict(Slot=str(slot['ID']), Material=replacements[slot['Material']]))
            ids[entry['Entity']] = self.entity(
                tag, transform['Translation'], transform['Rotation'], transform['Scale'],
                parent=ids[relationship['Parent']], **({'MeshRendererComponent': mesh} if mesh else {}))

    def primitive(self, name, mesh, surface, position, scale, rotation=(0, 0, 0)):
        slot = '0000000000000007' if mesh == CUBE else '000000000000000e'
        self.entity(name, position, rotation, scale, MeshRendererComponent=dict(
            Version=1, Mesh=mesh, Materials=[dict(Slot=slot, Material=surface)]))

    def camera(self, name, eye, at, lens, primary=False):
        self.entity(name, eye, orient(eye, at), CameraComponent=dict(
            Primary=primary, FixedAspectRatio=False, Camera=dict(
                ProjectionType=0, PerspectiveFOV=.75, PerspectiveNear=.045, PerspectiveFar=120,
                OrthographicSize=10, OrthographicNear=-1, OrthographicFar=1,
                PhysicalLens=dict(Version=1, Projection=True, FocalLengthMM=lens, SensorWidthMM=36,
                                  SensorHeightMM=24, Aperture=5.6, ShutterSeconds=1/60,
                                  ISO=100, FocusDistance=dist(eye, at)))))

    def spot(self, name, eye, at, color, intensity, radius, cone, shadow=False):
        self.entity(name, eye, orient(eye, at), SpotLightComponent=dict(
            Enabled=True, Color=vector(color), Intensity=intensity, Range=radius,
            InnerCone=.65*cone, OuterCone=cone, CastShadows=shadow, ShadowResolution=512))

    def sign(self, name, text, position, size, rotation=0):
        self.entity(name, position, (0, rotation, 0), (size,)*3, TextComponent=dict(
            TextString=text, FontFamily='', FontStyle=0, Color=vector((.92, .89, .80, 1)),
            Kerning=.009, LineSpacing=0))


def surface(name, rgb, roughness, metal=0, emission=(0, 0, 0), gain=1, **properties):
    path = ROOT / 'Surfaces' / f'{name}.hmat'
    write(ASSETS / path, {'Material': dict(material(name, rgb, roughness, metal, emission, gain), **properties)})
    return path.as_posix()


def car_overrides():
    imported = ASSETS / ROOT / 'CarConcept'
    overrides = {}
    for path in (imported / 'materials').glob('*.hmat'):
        authored = load(path)['Material']
        name = authored['Name']
        if name == 'Paint 1 Carmine':
            authored.update(Version=7, Name='Pavilion Carmine clearcoat',
                            NormalScale=.17, ClearcoatRoughness=.10, ClearcoatNormalScale=.061)
            authored['Textures']['ClearcoatNormal'] = deepcopy(authored['Textures']['Normal'])
        elif name == 'Rim2':
            authored.update(Version=12, Name='Pavilion satin machined rim', Roughness=.22,
                            AnisotropyStrength=.71, AnisotropyRotation=.22)
        elif name == 'Glass':
            authored.update(Name='Pavilion blue-grey automotive glazing',
                            BaseColor=vector((.80, .88, .94, 1)), IndexOfRefraction=1.51, Roughness=.045)
        else:
            continue
        target = ROOT / 'Surfaces' / f'{authored["Name"]}.hmat'
        write(ASSETS / target, {'Material': authored})
        overrides[path.relative_to(ASSETS).as_posix()] = target.as_posix()
    return overrides


def opaque_porcelain():
    overrides = {}
    for path in (ASSETS / ROOT / 'DiffuseTransmissionTeacup/materials').glob('*.hmat'):
        porcelain = load(path)['Material']
        porcelain['Name'] += ' | opaque control'
        porcelain.pop('DiffuseTransmissionFactor')
        porcelain.pop('DiffuseTransmissionColor')
        porcelain['Textures'].pop('DiffuseTransmissionWeight')
        target = ROOT / 'Surfaces' / f'{path.stem}-OpaquePorcelain.hmat'
        write(ASSETS / target, {'Material': porcelain})
        overrides[path.relative_to(ASSETS).as_posix()] = target.as_posix()
    return overrides


CAR_CAMERAS = (
    ('01 Automotive Gallery', (4.6, 2.02, 6.9), (.0, .8, -.55), 30),
    ('02 Front coachwork', (2.7, 1.29, 4.5), (-.0, .74, .76), 43),
    ('03 Machined front wheel', (2.15, .77, 2.55), (1.0, .56, 1.42), 56),
    ('04 Windshield and instrument panel', (1.95, 1.76, 2.9), (.05, 1.37, .02), 49),
    ('05 Cabin and upholstery', (1.33, 1.55, -.08), (-.20, 1.02, .17), 28),
    ('06 Rear lighting and body', (3.84, 1.28, -4.08), (0, .81, -.8), 38),
    ('07 Glass and woven metal collection', (3.9, 1.66, .25), (5.9, 1.33, -2.34), 39),
    ('08 Collection detail', (4.67, 1.57, -1.43), (5.88, 1.35, -2.25), 56),
)


def automotive(surfaces):
    room = Room()
    for i, args in enumerate(CAR_CAMERAS):
        room.camera(*args, primary=i == 0)
    architecture = Architecture()

    def box(label, finish, position, size):
        architecture.box((label, finish), position, size)

    box('Floors', 'Anorthosite', (0, -.105, -.45), (15, .21, 15.1))
    box('Walls', 'Graphite', (-7.4, 2.34, -.45), (.32, 4.68, 15.1))
    box('Walls', 'Graphite', (7.4, 2.34, -4.53), (.32, 4.68, 6.74))
    box('Walls', 'Graphite', (7.4, 2.34, 4.08), (.32, 4.68, 6.20))
    box('Lab passage header', 'Graphite', (7.4, 3.84, -.095), (.34, 1.68, 2.15))
    box('Walls', 'Graphite', (0, 2.34, -7.9), (14.6, 4.68, .32))
    box('Ceiling', 'Graphite', (0, 4.72, -.45), (15, .24, 15.1))
    for x in (-5.0, 5.0):
        box('Front entrance', 'Graphite', (x, 2.34, 6.92), (4.68, 4.68, .33))
    box('Front entrance', 'Graphite', (0, 4.09, 6.92), (5.32, 1.18, .33))
    box('Display platform', 'Plinth', (0, .13, 0), (5.12, .26, 7.38))
    for x in (-2.57, 2.57):
        box('Display edge', 'Bronze', (x, .236, 0), (.035, .046, 7.42))
    for z in (-3.72, 3.72):
        box('Display edge', 'Bronze', (0, .236, z), (5.18, .046, .035))
    for z in (-5.7, -2.85, 0, 2.85, 5.7):
        for x in (-6.9, 6.9):
            box('Structural bays', 'Bronze', (x, 2.30, z), (.11, 4.59, .22))
        box('Ceiling structure', 'Plinth', (0, 4.36, z), (10.9, .23, .78))
        box('Ceiling softboxes', 'Softbox', (0, 4.225, z), (10.62, .051, .55))
    for x in (-6.98, -6.69, 6.69):
        box('Recessed strip lighting', 'Warm', (x, .21, -.4), (.037, .05, 13.2))
    for x in range(-30, 31):
        box('Finned feature wall', 'Bronze', (x*.232, 2.22, -7.68), (.066, 4.12, .13))
    box('Title backing', 'Graphite', (-1.68, 2.92, -7.54), (7.14, 1.06, .13))
    room.sign('Exhibition title', 'PAVILION   /   COACHWORK', (-4.87, 2.89, -7.46), .37)
    room.sign('Exhibition subtitle', 'CARMINE CONCEPT   •   SURFACE AND LIGHT', (-4.86, 2.54, -7.46), .16)
    for z in (-4.35, -2.25, -.23):
        box('Collection plinths', 'Plinth', (5.9, .53, z), (1.58, 1.06, 1.46))
        box('Collection top', 'Anorthosite', (5.9, 1.07, z), (1.60, .06, 1.48))
    room.sign('Collection caption', 'MATERIALS COLLECTION', (6.94, 2.32, -4.89), .19, -pi/2)
    room.sign('Laboratory wayfinding', 'LIGHT LAB', (7.20, 3.28, -.85), .23, -pi/2)
    box('Porcelain comparison plinth', 'Plinth', (5.86, .56, 4.04), (1.60, 1.12, 1.90))
    box('Porcelain comparison top', 'Anorthosite', (5.86, 1.135, 4.04), (1.62, .05, 1.92))
    room.sign('Porcelain exhibit caption', 'PORCELAIN   /   DIFFUSE TRANSMISSION',
              (5.035, .91, 4.88), .104, -pi/2)
    cup = ROOT / 'DiffuseTransmissionTeacup/Model.hprefab'
    room.model('Porcelain | source diffuse transmission', cup, (5.87, 1.166, 3.57),
               (0, .20, 0), scale=4.6)
    room.model('Porcelain | opaque comparison', cup, (5.87, 1.166, 4.53),
               (0, .20, 0), scale=4.6, replacements=opaque_porcelain())
    room.spot('Porcelain raking backlight', (7.08, 1.63, 4.13), (5.84, 1.29, 4.10),
              (1, .72, .43), 20, 3.4, .61)

    room.model('Carmine Concept', ROOT / 'CarConcept/Model.hprefab', (0, .267, 0),
               replacements=car_overrides())
    room.model('Transmission vase and flowers', ROOT / 'GlassVaseFlowers/Model.hprefab',
               (5.80, 1.107, -2.25), (0, -1.0, 0), scale=2.85, exclude=('Flowers1', 'GlassAlpha'))
    room.model('Barn Lamp | directional brushing', Path('MaterialAnnex/AnisotropyBarnLamp/Model.hprefab'),
               (6.30, 1.108, -4.62), (-pi/2, -.20, 0), scale=3.5)
    room.model('Wicker | coated weave', Path('MaterialAnnex/ClearcoatWicker/Model.hprefab'),
               (5.9, 1.107, -.23), (0, -.6, 0), scale=1.0)
    for name, eye, at, color, watts, radius, cone in (
        ('Carmine front key', (1.6, 4.15, 3.7), (0, .7, 1), (1, .88, .76), 145, 11, .70),
        ('Wheel and trim wash', (4.70, 2.62, 2.38), (1, .55, .81), (.71, .85, 1), 65, 7, .58),
        ('Roof and glass key', (-2.08, 4.10, -.67), (0, 1.05, -.2), (.82, .92, 1), 100, 8, .68),
        ('Rear paint rim', (-1.55, 3.97, -4.27), (0, .86, -1.39), (1, .65, .39), 135, 8, .69),
        ('Collection spot', (4.72, 3.5, -1.9), (5.88, 1.08, -2.38), (1, .86, .76), 55, 7, .65),
        ('Collection accent', (4.65, 3.5, -4.35), (5.88, 1.08, -3.85), (.58, .74, 1), 42, 7, .66),
    ):
        room.spot(name, eye, at, color, watts, radius, cone)
    room.camera('09 Velvet under raking light', (3.9, 1.46, 3.20), (5.93, .69, 1.89), 42)
    room.model('Mystere Mango velvet | Sheen Chair', ROOT / 'SheenChair/Model.hprefab',
               (5.93, 0, 1.89), (0, -.91, 0), scale=1.52)
    room.sign('Velvet exhibit caption', 'MYSTERE VELVET', (6.95, 1.75, 1.22), .135, -pi/2)
    room.spot('Velvet cross-light', (6.70, 2.38, .72), (5.93, .68, 1.90),
              (1, .80, .64), 18, 3.7, .61)
    room.camera('10 Thin-film glass and metal', (4.18, 1.73, -2.44), (6.05, 1.45, -3.34), 44)
    room.primitive('Thin-film lamp pedestal', CUBE, surfaces['Plinth'], (6.05, .53, -3.34),
                   (.62, 1.06, .60))
    room.model('Iridescence Lamp | interference glass and metal', ROOT / 'IridescenceLamp/Model.hprefab',
               (6.05, 1.061, -3.34), (0, .23, 0), scale=1.68)
    room.spot('Thin-film oblique key', (5.45, 2.82, -4.25), (6.05, 1.53, -3.34),
              (.86, .93, 1), 16, 3.2, .49)
    return room, architecture


def cornell(surfaces, reference):
    room = Room()
    room.camera('01 Cornell chamber', (0, 2.1, 6.25), (0, 1.86, -.65), 29, primary=True)
    room.camera('02 Optical and coated samples', (.84, 1.86, 3.30), (.43, 1.09, -.38), 45)
    room.camera('03 Grazing light', (-1.89, 1.6, 2.06), (.41, .99, -.65), 43)
    architecture = Architecture()

    def box(name, finish, position, size):
        architecture.box((name, finish), position, size)

    neutral = 'Lab white' if reference else 'Lab stone'
    box('Room shell', neutral, (0, -.11, 0), (7.6, .22, 8.2))
    box('Room shell', neutral, (0, 4.14, 0), (7.6, .24, 8.2))
    box('Room shell', neutral, (0, 2.02, -4.02), (7.6, 4.06, .24))
    if reference:
        box('Red wall', 'Lab red', (-3.69, 2.02, 0), (.22, 4.06, 8.2))
    else:
        for z, length in ((-2.61, 2.99), (2.53, 3.12)):
            box('Red wall', 'Lab red', (-3.69, 2.02, z), (.22, 4.06, length))
        box('Red wall', 'Lab red', (-3.69, 3.53, 0), (.22, 1.05, 2.29))
    box('Green wall', 'Lab green', (3.69, 2.02, 0), (.22, 4.06, 8.2))
    box('Ceiling source', 'Softbox', (0, 3.99, -.4), (1.56, .07, 1.17))
    box('Neutral steps', neutral, (-1.32, .30, -.89), (1.68, .60, 1.22))
    box('Neutral steps', neutral, (.70, .56, -1.72), (2.10, 1.12, 1.12))
    box('Neutral steps', neutral, (1.61, .22, .38), (1.37, .44, 1.24))
    for x, finish in ((-2.74, 'Translucent paper'), (-2.20, 'Opaque paper')):
        architecture.quad(('Backlit sheets', finish), (x, 1.04, 1.46),
                          (.43, 0, 0), (0, .64, 0), (0, 0, 1))
        box('Sheet mounts', 'Bronze', (x, .34, 1.45), (.08, .68, .10))
    for name, position, scale in (
        ('Diffuse', (-1.80, .855, -.65), (.49, .49, .49)),
        ('Anisotropic aluminium', (-.86, .89, -.66), (.55, .55, .55)),
        ('Uncoated dielectric', (.23, 1.402, -1.54), (.55, .55, .55)),
        ('Clearcoated dielectric', (1.15, 1.402, -1.54), (.55, .55, .55)),
        ('Thin glass', (1.30, .69, .48), (.50, .50, .50)),
        ('Dispersive volume', (2.07, .69, .40), (.50, .50, .50)),
    ):
        room.primitive(name, SPHERE, surfaces[name], position, scale, (-.18, .42, 0))
    if reference:
        room.entity('Calibrated point source below panel', (0, 3.72, -.40), PointLightComponent=dict(
            Enabled=True, Color=vector((1, 1, 1)), Intensity=78, Range=14,
            CastShadows=True, ShadowResolution=512))
    else:
        room.sign('Lab title', 'CORNELL   /   LIGHT LAB', (-2.38, 2.82, -3.867), .33)
        room.sign('Lab subtitle', 'DIFFUSE   •   METAL   •   COATED   •   OPTICAL', (-2.37, 2.46, -3.867), .14)
        room.spot('Neutral key from ceiling', (0, 3.76, -.38), (0, .45, -1.1),
                  (1, .93, .82), 104, 10, .95)
        room.spot('Cool grazing light', (2.87, 2.36, 2.25), (.20, 1.10, -.38),
                  (.58, .73, 1), 47, 8, .67)
        room.spot('Neutral frontal fill', (-2.82, 2.62, 2.76), (-.89, .71, -.80),
                  (1, .87, .71), 47, 10, .74)
    return room, architecture


def join_room(scene, room, offset, caption):
    entities = scene['Entities']
    first = max(entry['Entity'] for entry in entities) + 1
    root_order = sum(entry['Relationship']['Parent'] == 0 for entry in entities)
    entities.append(dict(Entity=first, TagComponent=dict(Tag=caption),
                         Relationship=dict(Parent=0, Order=root_order),
                         TransformComponent=dict(Translation=vector(offset), Rotation=vector((0, 0, 0)),
                                                 Scale=vector((1, 1, 1)))))
    for entry in deepcopy(room.entities):
        entry['Entity'] += first
        relationship = entry['Relationship']
        relationship['Parent'] += first
        if 'CameraComponent' in entry:
            entry['CameraComponent']['Primary'] = False
            tag = entry['TagComponent']
            tag['Tag'] = f'{caption} / {tag["Tag"][3:]}'
        entities.append(entry)


def full_exhibition(importer, baseline, descriptor, car, lab, finishes):
    wing = Room()
    plan = Architecture()
    plan.box(('East wing promenade', 'Anorthosite'), (10.4, -.106, 10.9), (13.0, .21, 4.0))
    plan.box(('Entrance forecourt', 'Anorthosite'), (16, -.106, 9.8), (10.3, .21, 4.5))
    plan.box(('Lab threshold', 'Anorthosite'), (23.65, -.104, .9), (.76, .21, 2.2))
    plan.box(('Lab threshold lintel', 'Graphite'), (23.65, 3.38, .9), (.87, .68, 2.2))
    for z in (-.22, 2.02):
        plan.box(('Lab threshold reveals', 'Bronze'), (23.65, 1.5, z), (.88, 3, .13))
    plan.box(('Return path', 'Anorthosite'), (25.84, -.108, 8.45), (13.3, .21, 6.12))
    for x in (9.66, 11.25, 13.35, 18.65, 22.52):
        plan.box(('Entry bollards', 'Bronze'), (x, .34, 11.75), (.14, .68, .15))
        plan.box(('Bollard optics', 'Warm'), (x, .693, 11.75), (.12, .026, .13))
    wing.sign('Automotive entrance title', 'AUTOMOTIVE   /   EAST WING', (13.75, 3.86, 8.117), .33)
    cook_architecture(importer, baseline, wing, plan, 'EastWingArchitecture', finishes)

    original = load(ASSETS / 'Scenes/Pavilion.hazel')
    for room, position, title in ((wing, (0, 0, 0), 'East wing promenade'),
                                  (car, CAR_ORIGIN, 'Automotive'),
                                  (lab, LAB_ORIGIN, 'Cornell Lab')):
        join_room(original, room, position, title)
    track = ROOT / 'FullExhibition.hcam'
    # Keep the original aviation route and insert the wing on its return to the court.
    keys = [vector(row) for row in load(ASSETS / 'Pavilion/NightFlight-Cinematic.hcam')['Keys']]

    def key(duration, eye, at, lens=31, aperture=7, glare=.18, origin=(0, 0, 0)):
        keys.append(vector((duration, *add(eye, origin), *add(at, origin),
                            lens, aperture, dist(eye, at), glare)))

    key(5, (10.0, 2.08, 12.0), (16, 2.22, 8.6))
    key(4, (15.35, 1.95, 10.05), (16, 1.13, 1.0))
    key(4, (16.79, 1.86, 7.58), (15.92, .87, .65))
    key(4, (3.69, 1.64, 5.5), (0, .82, -.4), 34, origin=CAR_ORIGIN)
    key(4, (2.89, 1.31, 3.96), (.05, .77, .30), 41, 5.6, origin=CAR_ORIGIN)
    key(4, (2.48, .85, 2.8), (1, .53, 1.46), 49, 4.5, origin=CAR_ORIGIN)
    key(4, (2.11, .84, 1.88), (1, .57, 1.36), 53, 4.5, origin=CAR_ORIGIN)
    key(4, (2.4, 1.66, 1.62), (.12, 1.38, -.10), 43, 4.8, origin=CAR_ORIGIN)
    key(4, (1.55, 1.55, .24), (-.16, 1.12, .01), 34, 4.8, origin=CAR_ORIGIN)
    key(4, (2.45, 1.53, -1.97), (0, .82, -.84), 36, origin=CAR_ORIGIN)
    key(5, (3.63, 1.36, -3.57), (0, .83, -1.25), 35, origin=CAR_ORIGIN)
    key(4, (3.87, 1.50, -4.35), (3.13, 1.37, -1.95), 34, origin=CAR_ORIGIN)
    key(4, (4.08, 1.55, -4.39), (5.72, 1.45, -2.90), 36, origin=CAR_ORIGIN)
    key(2.5, (4.22, 1.62, -3.49), (6.08, 1.48, -4.26), 39, 5.6, origin=CAR_ORIGIN)
    key(2.5, (4.22, 1.62, -2.72), (6.05, 1.42, -3.34), 44, 5.6, origin=CAR_ORIGIN)
    key(4, (4.18, 1.58, -.88), (5.96, 1.42, -2.24), 48, 5.6, origin=CAR_ORIGIN)
    key(2, (4.30, 1.64, .87), (5.92, 1.48, -.22), 42, origin=CAR_ORIGIN)
    key(2, (4.43, 1.60, 1.54), (5.93, .78, 1.89), 42, 5.6, origin=CAR_ORIGIN)
    key(4, (4.53, 1.61, 2.27), (5.86, 1.40, 3.74), 34, 6.3, origin=CAR_ORIGIN)
    key(4, (4.49, 1.55, 3.47), (5.86, 1.36, 4.04), 37, 7, origin=CAR_ORIGIN)
    key(4, (4.68, 1.65, 2.45), (6.67, 1.48, 2.43), 31, 7, origin=CAR_ORIGIN)
    key(4, (5.58, 1.72, .78), (9.7, 1.64, 0), 30, origin=CAR_ORIGIN)
    key(4, (6.78, 1.70, .20), (11, 1.56, -.32), 29, origin=CAR_ORIGIN)
    key(4, (8.24, 1.70, .20), (12, 1.56, -.58), 29, origin=CAR_ORIGIN)
    key(4, (-1.95, 1.74, 2.64), (.41, 1.21, -.43), 30, origin=LAB_ORIGIN)
    key(4, (.60, 1.75, 3.87), (.13, 1.37, -.54), 35, origin=LAB_ORIGIN)
    key(4, (.99, 1.50, 2.96), (1.44, .86, .24), 42, 5.6, origin=LAB_ORIGIN)
    key(4, (2.21, 1.83, 3.62), (.13, 1.52, -1.15), 32, origin=LAB_ORIGIN)
    key(4, (1.45, 1.85, 6.62), (-.43, 1.78, -.51), 28, origin=LAB_ORIGIN)
    key(5, (25, 1.95, 10.22), (16, 2.45, 8.14))
    key(5, (17, 2.21, 12.67), (3.75, 2.55, 5.36))
    key(5, (12.2, 2.27, 14.53), (.12, 2.53, 4.46))
    write(ASSETS / track, dict(Version=1, Keys=keys))
    original['Scene'] = 'The Pavilion | Full Exhibition'
    write(ASSETS / 'Scenes/FullExhibition.hazel', original)
    launch = deepcopy(descriptor)
    launch['Project'].update(Name='The Pavilion | Full Exhibition', StartScene='Scenes/FullExhibition.hazel',
                             CameraTour=track.as_posix())
    write(PROJECT / 'RenderingShowcase-FullExhibition.hproj', launch)
    original['Presentation']['Shadows']['Resolution'] = 1024
    original['Presentation']['AmbientOcclusion']['Quality'] = 2
    original['Presentation']['ScreenReflections'].update(Quality=1, Steps=36)
    for entry in original['Entities']:
        for kind in ('SpotLightComponent', 'PointLightComponent'):
            light = entry.get(kind)
            if light and light['CastShadows']:
                light['ShadowResolution'] = 512 if kind == 'SpotLightComponent' else 256
        lens = entry.get('CameraComponent', {})
        for effect in ('DepthOfField', 'MotionBlur'):
            if effect in lens:
                lens[effect]['Quality'] = 'Balanced'
    original['Scene'] = 'The Pavilion | Full Exhibition High'
    write(ASSETS / 'Scenes/FullExhibition-High.hazel', original)
    launch['Project'].update(Name='The Pavilion | Full Exhibition High',
                             StartScene='Scenes/FullExhibition-High.hazel')
    write(PROJECT / 'RenderingShowcase-FullExhibition-High.hproj', launch)


def cook_architecture(importer, descriptor, room, geometry, name, surfaces):
    folder = ROOT / name
    with tempfile.TemporaryDirectory(prefix='hazel-exhibition-') as temporary:
        glb = Path(temporary) / f'{name}.glb'
        geometry.glb(glb)
        existing = ASSETS / folder / 'Source.glb'
        if existing.exists() and existing.read_bytes() != glb.read_bytes():
            raise ValueError(f'{existing} differs from the authoring recipe')
        if not existing.exists():
            subprocess.run([importer, 'import-glb', descriptor, glb, folder.as_posix()], check=True)
    for entry in load(ASSETS / folder / 'Model.hprefab')['Entities']:
        mesh = entry.get('MeshRendererComponent')
        if not mesh:
            continue
        label, finish = entry['TagComponent']['Tag'].split(' / ')
        slot, = load(ASSETS / mesh['Mesh'])['Mesh']['Slots']
        mesh['Materials'] = [dict(Slot=str(slot['ID']), Material=surfaces[finish])]
        room.entity(label, MeshRendererComponent=mesh)


def write_room(descriptor, name, room, presentation, track=None):
    scene_path = f'Scenes/{name}.hazel'
    write(ASSETS / scene_path, dict(SceneVersion=3, Scene=f'The Pavilion | {name}',
                                   Presentation=presentation, Entities=room.entities))
    project = deepcopy(descriptor)
    project['Project'].update(Name=f'The Pavilion | {name}', StartScene=scene_path)
    project['Project'].pop('CameraTour', None)
    if track:
        project['Project']['CameraTour'] = track
    write(PROJECT / f'RenderingShowcase-{name}.hproj', project)


def compose(importer):
    baseline = PROJECT / 'RenderingShowcase.hproj'
    descriptor = load(baseline)
    shadows = dict(Enabled=True, Distance=24, Resolution=1024, SplitLambda=.65,
                   NormalBias=.20, DepthBias=.05, Blend=.15)
    studio = dict(Mode='SceneReferred', Exposure=0, TemporalAA=True, Background=vector((.104, .114, .129, 1)),
                  Environment=dict(Asset='Environments/Studio.henv', Yaw=.52, Gain=.79, Lighting=True, Background=True),
                  ScreenReflections=dict(Enabled=True, Quality=1, Steps=36, Distance=13, Thickness=.13),
                  AmbientOcclusion=dict(Enabled=True, Quality=2, Radius=.45, Strength=.65, Falloff=.615),
                  Bloom=dict(Enabled=True, Intensity=.060, Radius=.84),
                  Shadows=shadows)
    reference = dict(Mode='SceneReferred', Exposure=0, TemporalAA=False,
                     Background=vector((.18, .18, .18, 1)), Shadows=dict(shadows, Distance=16))
    surfaces = {
        'Anorthosite': surface('Honed anorthosite', (.13, .155, .19), .255),
        'Graphite': surface('Graphite wall panels', (.038, .050, .069), .58),
        'Plinth': surface('Dark plinth stone', (.048, .057, .072), .36),
        'Bronze': surface('Dark champagne bronze', (.44, .30, .16), .33, .88),
        'Softbox': surface('Ceiling diffusion panel', (.72, .71, .68), .54, emission=(1, .92, .82), gain=5.4),
        'Warm': surface('Amber guide strip', (.52, .40, .22), .42, emission=(1, .64, .27), gain=3.4),
        'Lab white': surface('Neutral laboratory paint', (.72, .72, .72), .86),
        'Lab stone': surface('Warm neutral laboratory stone', (.53, .49, .43), .55),
        'Lab red': surface('Cornell red', (.58, .063, .048), .81),
        'Lab green': surface('Cornell green', (.075, .42, .088), .81),
        'Diffuse': surface('Matte laboratory reference', (.43, .43, .43), .86, Version=4, SpecularFactor=0),
        'Anisotropic aluminium': surface('Anisotropic aluminium', (.66, .70, .76), .28, .94, Version=12,
                                         AnisotropyStrength=.73, AnisotropyRotation=.28),
        'Uncoated dielectric': surface('Uncoated red ceramic', (.36, .048, .023), .31),
        'Clearcoated dielectric': surface('Coated red ceramic', (.36, .048, .023), .31, Version=6,
                                          ClearcoatFactor=1, ClearcoatRoughness=.065),
        'Thin glass': surface('Thin blue optical interface', (.63, .82, .93), .074, Version=8,
                              IndexOfRefraction=1.52, TransmissionFactor=1),
        'Dispersive volume': surface('Dispersive amber volume', (.99, .91, .72), .055, Version=11,
                                     IndexOfRefraction=1.54, TransmissionFactor=1, ThicknessFactor=.6,
                                     AttenuationDistance=.22, AttenuationColor=vector((.96, .69, .39)), Dispersion=.75),
        'Translucent paper': surface('Warm translucent paper', (.82, .74, .55), .79, DoubleSided=True,
                                     Version=13, DiffuseTransmissionFactor=.82,
                                     DiffuseTransmissionColor=vector((1, .75, .40))),
        'Opaque paper': surface('Warm opaque paper', (.82, .74, .55), .79, DoubleSided=True),
    }
    car, car_architecture = automotive(surfaces)
    lab, lab_architecture = cornell(surfaces, False)
    fixed, fixed_architecture = cornell(surfaces, True)
    cook_architecture(importer, baseline, car, car_architecture, 'AutomotiveArchitecture', surfaces)
    cook_architecture(importer, baseline, lab, lab_architecture, 'LabArchitecture', surfaces)
    cook_architecture(importer, baseline, fixed, fixed_architecture, 'LabReferenceArchitecture', surfaces)
    write_room(descriptor, 'Automotive', car, studio)
    write_room(descriptor, 'CornellExhibition', lab, studio)
    write_room(descriptor, 'CornellReference', fixed, reference)
    full_exhibition(importer, baseline, descriptor, car, lab, surfaces)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('importer', type=Path)
    compose(parser.parse_args().importer.resolve())
