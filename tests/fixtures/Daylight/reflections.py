"""Derive two probe-free controls from a Headland project created by generate.py.

Run with the input folder and a new private destination. The mirror uses
the court's geometry at its authored scale. Omit the room for a true sky
miss, then stand the 18 percent floor behind the camera, facing the mirror.
With the direct term disabled the wall receives only mean sky in A2-R.
"""
import json
from pathlib import Path
import shutil
import sys


def control(source, destination, wall):
    text = (source/'Assets/Scenes/Court.hazel').read_text()
    top, *bodies = text.split('  - Entity: ')
    output = [top]
    order = 0
    for body in bodies:
        uid, *lines = body.splitlines()
        record = dict((k, json.loads(value)) for k, value in
                      (line.strip().split(': ', 1) for line in lines))
        tag = record['TagComponent']['Tag']
        if tag not in ('Meter', 'Helios', 'Mirror') and not (wall and tag == 'Grey'):
            continue
        record['Relationship']['Order'] = order
        order += 1
        pose = record['TransformComponent']
        if tag == 'Meter':
            record['CameraComponent']['Camera']['PerspectiveFOV'] = .95993109
            pose.update(Translation=[0, 1.65, 4.5], Rotation=[0, 0, 0])
        if tag == 'Mirror':
            pose.update(Translation=[2.55, .78, 1.89])
        if tag == 'Grey':
            pose.update(Translation=[0, 3.65, 6.25], Rotation=[-1.5707963267948966, 0, 0])
        output.append('  - Entity: '+uid+'\n')
        output.extend('    '+key+': '+json.dumps(value)+'\n' for key, value in record.items())
    assert order == 3 + wall
    name = 'Wall' if wall else 'Miss'
    path = destination / ('Assets/Scenes/'+name+'.hazel')
    assert not path.exists()
    path.write_text(''.join(output).replace('Scene: Court', 'Scene: '+name))


if __name__ == '__main__':
    original, result = map(Path, sys.argv[1:])
    shutil.copytree(original, result)
    for has_wall in (False, True):
        control(original, result, has_wall)
