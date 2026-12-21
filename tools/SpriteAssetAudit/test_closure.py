"""Run with the matching Release SpriteAssetAudit executable as the only argument."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def check(auditor, work):
    checkout = Path(__file__).resolve().parents[2]
    project = work/'Starter3D'
    shutil.copytree(checkout/'examples/Starters/Starter3D', project)
    assets = project/'Assets'
    start = 'Scenes/Start.hazel'
    scene = 'Scenes/Deuxième départ.hazel'
    package = 'Native/Direct_v1/Import.himport'
    prefab = 'Native/Direct_v1/UnitCube.hprefab'
    geometry = 'Native/Direct_v1/generations/0000000000000002/UnitCube.hgeom'
    stale = geometry.replace('0000000000000002', '0000000000000001')
    (assets/stale).parent.mkdir()
    (assets/stale).write_bytes(b'stale')
    (assets/'unrelated.hazel').write_bytes(b'unparseable')
    shutil.copyfile(assets/start, assets/scene)
    # A script in the imported prefab references another prefab with a cycle.
    # This tests traversal through both an accepted import and a script field.
    child = 'Child.hprefab'
    icon = 'Child.png'
    shutil.copyfile(checkout/'tests/fixtures/AuthoringProject/Assets/Textures/Checkerboard.png', assets/icon)
    script = """
    ScriptComponent:
      ClassName: Closure.Test
      ScriptFields: [{Name: Target, Type: Prefab, Data: Child.hprefab}]
"""
    with (assets/prefab).open('a', encoding='utf-8') as file:
        file.write(script)
    (assets/child).write_text("""PrefabVersion: 3
PrefabRoot: 1
SceneVersion: 3
Scene: Child
Presentation: {Mode: DisplayReferred, Background: [0, 0, 0, 1]}
Entities:
  - Entity: 1
    Relationship: {Parent: 0, Order: 0}
    TagComponent: {Tag: Child}
    TransformComponent: {Translation: [0, 0, 0], Rotation: [0, 0, 0], Scale: [1, 1, 1]}
    SpriteRendererComponent: {Color: [1, 1, 1, 1], TexturePath: Child.png, TilingFactor: 1}
""" + script.replace('Closure.Test', 'Closure.Child'), encoding='utf-8')

    def run(roots, output, success=True):
        inventory = work/'roots.txt'
        inventory.write_text('\n'.join(roots)+'\n', encoding='utf-8')
        result = subprocess.run([auditor, assets, inventory, '--project', project/'Starter3D.hproj',
                                 '--closure', output], cwd=work, capture_output=True, timeout=20,
                                env=dict(os.environ, HAZEL_RESOURCES=str(checkout/'Hazel/Resources')))
        assert (result.returncode == 0) == success, (result.stdout, result.stderr)

    roots = [scene, start, package]
    output = work/'closure.json'
    run(roots, output)
    accepted = output.read_bytes()
    closure = json.loads(accepted)
    assert closure['version'] == 1 and set(closure['dependencies']) == {*roots, '$project'}
    for root in roots:
        files = closure['dependencies'][root]
        assert files == sorted(set(files)) and root not in files and stale not in files
        assert {prefab, child, icon, geometry, 'Native/Direct_v1/Surface.hmat'} <= set(files)
        assert closure['scripts'][root] == ['Closure.Child', 'Closure.Test']
    assert closure['dependencies'][start] == closure['dependencies'][scene]
    assert package in closure['dependencies'][scene]
    assert len([f for f in closure['dependencies'][start] if f.endswith('.hlight')]) == 4
    run(reversed(roots), work/'repeat.json')
    assert (work/'repeat.json').read_bytes() == accepted
    run([child], output, False)
    assert output.read_bytes() == accepted
    (assets/icon).unlink()
    run([scene], work/'failed.json', False)
    assert not (work/'failed.json').exists()
    print('PASS: ordered per-root closure, accepted geometry and light, cyclic prefab scripts, missing dependency, no overwrite')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='Hazel closure é ') as temporary:
        check(Path(sys.argv[1]).resolve(), Path(temporary))
