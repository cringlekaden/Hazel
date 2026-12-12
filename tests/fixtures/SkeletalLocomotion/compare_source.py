#!/usr/bin/env python3
"""Compare native joint matrices with a standalone FP64 glTF TRS/FK evaluator."""
import bisect
import json
import math
import struct
import sys
from pathlib import Path


def normalized(q):
    length = math.sqrt(sum(x * x for x in q))
    return tuple(x / length for x in q)


def lerp(a, b, u):
    return tuple(x + (y - x) * u for x, y in zip(a, b))


def rotation(a, b, u, spherical):
    cosine = sum(x * y for x, y in zip(a, b))
    if cosine < 0:
        b, cosine = tuple(-x for x in b), -cosine
    if not spherical or cosine > 1 - 1e-12:
        return normalized(lerp(a, b, u))
    angle = math.acos(min(1., cosine))
    p, q = math.sin((1 - u) * angle), math.sin(u * angle)
    return normalized(tuple(p * x + q * y for x, y in zip(a, b)))


def matrix(t, q, s):
    x, y, z, w = normalized(q)
    basis = ((1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)),
             (2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)),
             (2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)))
    return tuple(basis[r][c]*s[c] if c < 3 and r < 3 else
                 t[r] if c == 3 and r < 3 else float(c == r)
                 for c in range(4) for r in range(4))


def product(a, b):
    return tuple(sum(a[k*4+r] * b[c*4+k] for k in range(4))
                 for c in range(4) for r in range(4))


class Reference:
    def __init__(self, path):
        self.document = json.loads(path.read_text())
        self.buffers = [(path.parent / buffer['uri']).read_bytes() for buffer in self.document['buffers']]
        self.nodes = self.document['nodes']
        self.hierarchy = []

        def visit(index, parent):
            entry = len(self.hierarchy)
            self.hierarchy.append((index, parent))
            for child in self.nodes[index].get('children', []):
                visit(child, entry)

        scene = self.document['scenes'][self.document.get('scene', 0)]
        for node in scene['nodes']:
            visit(node, None)
        self.clips = []
        for name in ('Idle_Loop', 'Walk_Loop', 'Jog_Fwd_Loop'):
            source = next(item for item in self.document['animations'] if item['name'] == name)
            tracks = {}
            for channel in source['channels']:
                sampler = source['samplers'][channel['sampler']]
                interpolation = sampler.get('interpolation', 'LINEAR')
                if interpolation not in ('LINEAR', 'STEP'):
                    raise ValueError(f'Unexpected interpolation in the portable reference: {interpolation}')
                target = channel['target']
                times = [value[0] for value in self.accessor(sampler['input'])]
                tracks[target['node'], target['path']] = times, self.accessor(sampler['output']), interpolation
            self.clips.append(tracks)

    def accessor(self, index):
        a = self.document['accessors'][index]
        v = self.document['bufferViews'][a['bufferView']]
        if a.get('sparse') or a['componentType'] != 5126:
            raise ValueError('Portable source fixture expects standard dense float tracks')
        width = {'SCALAR': 1, 'VEC3': 3, 'VEC4': 4}[a['type']]
        offset = a.get('byteOffset', 0) + v.get('byteOffset', 0)
        step = v.get('byteStride', width * 4)
        return [struct.unpack_from('<' + 'f'*width, self.buffers[v['buffer']], offset+i*step)
                for i in range(a['count'])]

    def local(self, clip, node, time):
        channels = self.clips[clip]
        result = []
        for path, default in (('translation', (0,0,0)), ('rotation', (0,0,0,1)), ('scale', (1,1,1))):
            curve = channels.get((node, path))
            if curve is None:
                result.append(self.nodes[node].get(path, default))
                continue
            times, data, interpolation = curve
            index = bisect.bisect_right(times, time)
            if index == 0 or index == len(times):
                result.append(data[0 if index == 0 else -1])
                continue
            if interpolation == 'STEP':
                result.append(data[index - 1])
                continue
            u = (time-times[index-1]) / (times[index]-times[index-1])
            a, b = data[index-1:index+1]
            result.append(rotation(normalized(a), normalized(b), u, True) if path == 'rotation' else lerp(a, b, u))
        return result

    def pose(self, clip, time):
        models = []
        for node, parent in self.hierarchy:
            if 'matrix' in self.nodes[node]:
                local = self.nodes[node]['matrix']
            elif clip == 3:
                a, b = self.local(0, node, time), self.local(1, node, time)
                local = matrix(lerp(a[0], b[0], .5), rotation(a[1], b[1], .5, False), lerp(a[2], b[2], .5))
            else:
                local = matrix(*self.local(clip, node, time))
            models.append(local if parent is None else product(models[parent], local))
        return models


if __name__ == "__main__":
    reference = Reference(Path(sys.argv[1]))
    errors = [[] for _ in range(4)]
    with Path(sys.argv[2]).open() as trace:
        for header in trace:
            tag, clip, time, count = header.split()
            if tag != 'P':
                raise ValueError('Invalid trace header')
            clip, count = int(clip), int(count)
            expected = reference.pose(clip, float(time))
            if len(expected) != count:
                raise ValueError('Rig hierarchy differs')
            for transform in expected:
                actual = list(map(float, next(trace).split()))
                errors[clip].append(math.dist(actual[12:15], transform[12:15]))
    for name, values in zip(('Idle', 'Walk', 'Run', 'Idle to Walk 50%'), errors):
        values.sort()
        print(f'{name}: {len(values)} model-joint positions, p95={values[int(.95*len(values))]*1000:.4f} mm, max={values[-1]*1000:.4f} mm')
