#!/usr/bin/env python3
"""Generate the Milestone 1 analytic glTF and its hand-derived checkpoints."""
import json
import math
import struct
import sys
from pathlib import Path


def generate(destination):
    data = bytearray()
    views, accessors = [], []

    def attribute(shape, fmt, rows, bounds=False):
        while len(data) % 4:
            data.append(0)
        offset = len(data)
        for row in rows:
            data.extend(struct.pack('<' + fmt * len(row), *row))
        views.append(dict(buffer=0, byteOffset=offset, byteLength=len(data) - offset))
        field = dict(bufferView=len(views) - 1, componentType={'f': 5126, 'H': 5123}[fmt],
                     type=shape, count=len(rows))
        if bounds:
            field.update(min=list(map(min, zip(*rows))), max=list(map(max, zip(*rows))))
        accessors.append(field)
        return len(accessors) - 1

    points = [(0, 0, 0), (1, 0, 0), (0, 1, 0), (1, 1, 0)]
    positions = attribute('VEC3', 'f', points, True)
    weights = attribute('VEC4', 'f', [(1, 0, 0, 0), (.5, .5, 0, 0),
                                      (0, 1, 0, 0), (0, 1, 0, 0)])
    joints = attribute('VEC4', 'H', [(1, 0, 0, 0)] * 4)
    indices = attribute('SCALAR', 'H', [(0,), (1,), (2,), (3,)])
    ibm = attribute('MAT4', 'f', [(1,0,0,0, 0,1,0,0, 0,0,1,0, -1,0,0,1),
                                  (1,0,0,0, 0,1,0,0, 0,0,1,0, -1,0,0,1)])
    times = attribute('SCALAR', 'f', [(0,), (2,)], True)
    linear = attribute('VEC3', 'f', [(0, 0, 0), (2, 0, 0)])
    cubic = attribute('VEC3', 'f', [(0,0,0), (1,0,0), (0,2,0),
                                    (0,0,0), (1,0,0), (0,0,0)])
    step_times = attribute('SCALAR', 'f', [(0,), (1,)], True)
    step = attribute('VEC4', 'f', [(0,0,0,1), (0,0,math.sqrt(.5),math.sqrt(.5))])
    marker = attribute('VEC3', 'f', [(0,0,0), (0,.125,0), (-.125,0,0)], True)
    document = dict(
        asset=dict(version='2.0', generator='Hazel analytic skin fixture'),
        buffers=[dict(byteLength=len(data))], bufferViews=views, accessors=accessors,
        scenes=[dict(nodes=[0, 4])], scene=0,
        nodes=[dict(name='Helper', children=[1], translation=[1,0,0]),
               dict(name='Joint A', children=[2]),
               dict(name='Joint B', children=[3]),
               dict(name='Marker', mesh=1, translation=[0,1,0]),
               dict(name='Transformed skin node', mesh=0, skin=0, translation=[17,0,0])],
        skins=[dict(joints=[2,1], inverseBindMatrices=ibm, skeleton=1)],
        materials=[dict(name='Analytic Red', pbrMetallicRoughness=dict(baseColorFactor=[.8,.2,.1,1]))],
        meshes=[dict(primitives=[dict(attributes=dict(POSITION=positions, JOINTS_0=joints,
                                                       WEIGHTS_0=weights), indices=indices,
                                      mode=5, material=0)]),
                dict(primitives=[dict(attributes=dict(POSITION=marker), material=0)])],
        animations=[dict(name='Analytic', channels=[
            dict(sampler=0, target=dict(node=2, path='translation')),
            dict(sampler=1, target=dict(node=0, path='translation')),
            dict(sampler=2, target=dict(node=2, path='rotation'))],
            samplers=[dict(input=times, output=linear, interpolation='LINEAR'),
                      dict(input=times, output=cubic, interpolation='CUBICSPLINE'),
                      dict(input=step_times, output=step, interpolation='STEP')])])
    encoded = json.dumps(document, separators=(',', ':')).encode()
    encoded += b' ' * (-len(encoded) % 4)
    data += bytes(-len(data) % 4)
    destination.write_bytes(struct.pack('<4sIIII', b'glTF', 2, 28 + len(encoded) + len(data),
                                        len(encoded), 0x4e4f534a) + encoded +
                            struct.pack('<II', len(data), 0x004e4942) + data)


if __name__ == '__main__':
    generate(Path(sys.argv[1]))
