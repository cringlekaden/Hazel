"""Generate original connected glass vessel sources. Cook with HazelProject."""
import math
from pathlib import Path
import struct
import sys
from generate_import_fixtures import Model


def vessel(model, name, sides, profile):
    positions, normals, triangles = [], [], []
    # Trace a section from the underside across the outside, lip and inner bowl.
    # Duplicate corners for flat shading. Exact positions weld across seams.
    rings = []
    for radius, height in profile:
        if sides == 4:
            rings.append([(x*radius, height, z*radius) for x, z in [(1,1),(-1,1),(-1,-1),(1,-1)]])
        else:
            rings.append([(math.cos(2*math.pi*i/sides)*radius, height,
                           math.sin(2*math.pi*i/sides)*radius) for i in range(sides)])
    for lower, upper in zip(rings, rings[1:]):
        for j in range(sides):
            a, b, c, d = lower[j-1], upper[j-1], upper[j], lower[j]
            for tri in ((a,b,c), (a,c,d)):
                if len(set(tri)) < 3:
                    continue
                u, v = [[x-y for x,y in zip(t,a)] for t in tri[1:]]
                n = [u[k-2]*v[k-1]-u[k-1]*v[k-2] for k in range(3)]
                normals.extend([tuple(x/math.hypot(*n) for x in n)]*3)
                triangles.extend(range(len(positions), len(positions)+3))
                positions.extend(tri)

    def vectors(data):
        return model.accessor(model.view(b''.join(struct.pack('<3f',*v) for v in data)),
                              5126, len(data), 'VEC3', minimum=list(map(min,zip(*data))),
                              maximum=list(map(max,zip(*data))))
    attributes = dict(POSITION=vectors(positions), NORMAL=vectors(normals))
    indices = model.accessor(model.view(struct.pack(f'<{len(triangles)}H',*triangles)),
                             5123, len(triangles), 'SCALAR')
    return dict(name=name, primitives=[dict(attributes=attributes, indices=indices, material=0)])


def main(path):
    model = Model()
    pot = vessel(model, "Square", 4, [(0,-.5),(.5,-.5),(.5,.5),(.4,.5),(.4,-.4),(0,-.4)])
    vase = vessel(model, "Fluted", 48, [(0,-.5),(.32,-.5),(.42,-.44),(.49,-.29),(.5,-.12),
                                      (.46,.04),(.27,.32),(.26,.44),(.31,.5),(.25,.5),
                                      (.21,.44),(.22,.31),(.41,.02),(.45,-.12),(.44,-.28),
                                      (.38,-.4),(.29,-.44),(0,-.44)])
    model.doc.update(meshes=[pot,vase],nodes=[dict(mesh=0),dict(mesh=1,translation=[2,0,0])],
                     scenes=[dict(nodes=[0,1])],scene=0,
                     materials=[dict(name="Glass",pbrMetallicRoughness=dict(metallicFactor=0,roughnessFactor=0),
                                     extensions=dict(KHR_materials_transmission=dict(transmissionFactor=1),
                                                     KHR_materials_volume=dict(thicknessFactor=.1)))],
                     extensionsUsed=["KHR_materials_transmission","KHR_materials_volume"])
    path.write_bytes(model.bytes())


if __name__ == "__main__":
    main(Path(sys.argv[1]))
