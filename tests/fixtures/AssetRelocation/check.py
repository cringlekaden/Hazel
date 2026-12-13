"""Exercise relocation publication and restart recovery on a disposable Surveyor fixture."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import time


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def inventory(project):
    return {p.relative_to(project).as_posix(): digest(p) for p in project.rglob('*')
            if p.is_file() and p.name != '.hazel-relocation.lock'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    parser.add_argument('destination', type=Path, help='new project copy')
    args = parser.parse_args()
    project = args.destination.resolve()
    source = Path(__file__).resolve().parents[3] / 'tests/fixtures/AssetRelocation/Surveyor'
    shutil.copytree(source, project)
    descriptor = project / 'Surveyor.hproj'
    assets = project / 'Assets'

    def run(command, expected=0, failure=None):
        env = os.environ.copy()
        if failure:
            env['HAZEL_TEST_RELOCATION_FAILURE'] = failure
        start = time.perf_counter()
        result = subprocess.run([args.binary.resolve(), *command], env=env, capture_output=True, text=True)
        assert result.returncode == expected, (command, result.returncode, result.stdout, result.stderr)
        service = [float(line.split('=')[1]) for line in result.stdout.splitlines() if line.startswith('relocation_ms=')]
        return {'process_ms': round((time.perf_counter() - start) * 1000, 2),
                'relocation_ms': service[0] if service else None}

    def move(old, new, **kwargs):
        return run(['--relocate', descriptor, old, new], **kwargs)

    variant = project / 'Variant.hproj'
    shutil.copyfile(descriptor, variant)
    markers = assets / 'Characters/MeasuredStep.hclips.hmarkers'
    markers.write_text('{"Version":1,"Clips":{}}')
    before = inventory(project)
    graph = 'Surveyor.hskgraph'
    target = 'Characters/Relay.hskgraph'
    for boundary in ('transit', 'moved', 'backup', 'document', 'publication'):
        for crash in (False, True):
            move(graph, target, expected=86 if crash else 1, failure=('exit-' if crash else '') + boundary)
            if crash:
                run(['--recover-relocation', assets])
            assert before == inventory(project), boundary
    for old, new in ((graph, 'Characters/MeasuredStep.hclips'), ('Characters', 'Characters/Surveyor/A'),
                     (graph, 'Missing/A.hskgraph'), ('Missing.hskgraph', target), (graph, '../A.hskgraph')):
        move(old, new, expected=1)
        assert before == inventory(project), (old, new)
    move('Scenes/Binding.hazel', 'Scenes/Interrupted.hazel', expected=86, failure='exit-publication')
    assert descriptor.is_file() and 'Scenes/Interrupted.hazel' in descriptor.read_text()
    run(['--recover-relocation', assets])
    assert before == inventory(project)
    material = 'Characters/Surveyor/materials/a1ccf115fe59aab9.hmat'
    for failure in ('missing-manifest-stage', 'exit-manifest'):
        crash = failure.startswith('exit-')
        move(material, 'Characters/Surface.hmat', expected=86 if crash else 1, failure=failure)
        run(['--recover-relocation', assets])
        assert before == inventory(project), failure
    move('Characters/MeasuredStep.hclips', 'Step.hclips', expected=86, failure='exit-markers')
    run(['--recover-relocation', assets])
    assert before == inventory(project)
    move('Characters/MeasuredStep.hclips', 'Step.hclips')
    assert (assets / 'Step.hclips.hmarkers').read_bytes() == b'{"Version":1,"Clips":{}}'
    move('Step.hclips', 'Characters/MeasuredStep.hclips')
    timings = {}
    timings['graph'] = move(graph, target)
    assert digest(assets / target) == before['Assets/' + graph]
    assert target in (assets / 'Scenes/Binding.hazel').read_text()
    move(target, 'Characters/relay.hskgraph')
    assert 'relay.hskgraph' in os.listdir(assets / 'Characters')
    timings['folder'] = move('Characters', 'Crew')
    scene = (assets / 'Scenes/Binding.hazel').read_text()
    assert 'Crew/relay.hskgraph' in scene and 'Crew/Surveyor/meshes/' in scene
    assert 'Crew/MeasuredStep.hclips' in (assets / 'Crew/relay.hskgraph').read_text()
    manifest = (assets / 'Crew/Surveyor/Import.himport').read_text()
    for value in ('fd1a5fac24d9af37', 'c5e6261c867237e9', 'Crew/Surveyor/Model.hprefab'):
        assert value in manifest
    for path, value in before.items():
        if path.endswith(('.hgeom', '.hclips', '.cs', '.bin')):
            assert value == digest(project / path.replace('Assets/Characters/', 'Assets/Crew/'))
    timings['material'] = move('Crew/Surveyor/materials/a1ccf115fe59aab9.hmat', 'Crew/Surface.hmat')
    assert 'Crew/Surface.hmat' in (assets / 'Crew/Surveyor/meshes/37da783870082315.hmesh').read_text()
    timings['texture'] = move('Interface/go.png', 'Interface/advance.png')
    assert 'Interface/advance.png' in (assets / 'Scenes/Binding.hazel').read_text()
    timings['static_mesh'] = move('Native/Direct_v1', 'Shore')
    medians = {}
    for category, old, new in [('graph', 'Crew/relay.hskgraph', 'Crew/Motion.hskgraph'),
                               ('folder', 'Shore', 'Reef')]:
        samples = []
        for _ in range(3):
            samples.extend([move(old, new)['relocation_ms'], move(new, old)['relocation_ms']])
        medians[category] = round(statistics.median(samples), 3)
    move('Scenes/Binding.hazel', 'Scenes/Renamed.hazel', expected=86, failure='exit-committed')
    run(['--recover-relocation', assets])
    assert 'Scenes/Renamed.hazel' in descriptor.read_text() and variant.read_bytes() == descriptor.read_bytes()
    assert (assets / 'Scenes/Renamed.hazel').is_file() and not (assets / 'Scenes/Binding.hazel').exists()
    print(json.dumps({'verdict': 'PASS', 'operations': timings, 'six_move_service_median_ms': medians}, indent=2))


if __name__ == '__main__':
    main()
