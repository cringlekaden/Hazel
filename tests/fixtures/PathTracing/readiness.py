"""Exercise first display and failure handling. Run on a visible Metal desktop.
Requires the corresponding Release host(s) built in this checkout.
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess

from stride import prepare

ROOT = Path(__file__).resolve().parents[3]


def check(folder, app, guided, missing):
    raster = guided is None
    case = f'{app}-{"guided" if guided else "raw"}-{"missing" if missing else "valid"}'
    if raster:
        case = 'Hazelnut-missing-project'
    run = folder/case
    run.mkdir()
    project = run/'project'
    prepare(project)
    name = 'Stride2.hproj'
    if raster:
        name = 'missing.hproj'
    elif not guided:
        # Moving Stride can supply a prior-pose preview without a completed
        # Reference ticket. Use an immutable scene for this positive control.
        source = ROOT/'examples/RenderingReference'
        name = 'RenderingReference-Cornell.hproj'
        for file in (name, 'Assets/Scenes/Cornell_v1.hazel'):
            shutil.copyfile(source/file, project/file)
    exe = ROOT/'bin/Release-macos-arm64'/app/app
    lib = 'PathTraceGuided256.metallib' if guided else 'PathTrace256.metallib'
    env = {k: v for k, v in os.environ.items() if not k.startswith(('HAZEL_', 'MTL_'))}
    for key, child in [('HOME', 'home'), ('CFFIXED_USER_HOME', 'home'), ('TMPDIR', 'tmp'),
                       ('HAZEL_SAVE_ROOT', 'saves'), ('HAZEL_DATA', 'data')]:
        (run/child).mkdir(exist_ok=True)
        env[key] = str(run/child)
    env.update(HAZEL_PATH_TRACE='1', HAZEL_METAL_TRACE='1', HAZEL_OUTPUT_RESOLUTION='1280x720')
    if missing and not raster:
        if not (exe.parent/'Resources/shaders/metal'/lib).is_file():
            raise RuntimeError('Missing baseline shader ' + lib)
        shutil.copytree(exe.parent/'Resources', run/'Resources', ignore=shutil.ignore_patterns(lib))
        env['HAZEL_RESOURCES'] = str(run/'Resources')
    args = [exe, '--metal', '--smoke-test', '--project', project/name]
    if not raster:
        args.append('--path-denoised=50,1,4' if guided else '--path-trace')
    if app == 'Hazelnut':
        args += ['--no-restore', '--presentation-viewport']
    with (run/'log').open('w') as out:
        result = subprocess.run(args, env=env, cwd=run, timeout=70, stdout=out, stderr=subprocess.PIPE)
    (run/'stderr').write_bytes(result.stderr)
    log = (run/'log').read_text()
    errors = []
    if raster:
        if result.returncode != 1 or 'missing.hproj' not in log or 'Missing/unreadable document' not in log or 'SMOKE PASS' in log:
            errors.append('expected an explicit document failure')
    elif missing:
        if result.returncode != 1 or lib not in log or 'SMOKE PASS' in log:
            errors.append('expected a named library failure')
    else:
        # Zero timestamps, UI-only progress and a final clear are insufficient.
        pattern = (r'EDITOR_PRESENT .*?path=[1-9]\d* .*?timestamp=([\d.]+)' if app == 'Hazelnut'
                   else r'PATH_PRESENT frame=[1-9]\d* timestamp=([\d.]+)')
        if not any(float(t) > 0 for t in re.findall(pattern, log)):
            errors.append('no positive path display')
        if result.returncode or 'SMOKE PASS' not in log or 'Switching to reference' in log:
            errors.append('mode or teardown failed')
    if not re.search(r'METAL_FINAL submitted=(\d+) completed=\1 .*?errors=0 .*?live_attachment_generations=0 pending_bytes=0', log):
        errors.append('missing clean Metal drain')
    if errors:
        raise RuntimeError(f'{case} {errors} — see {run}/log')
    print('PASS', case, flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('out', type=Path)
    parser.add_argument('--host', choices=['Nutella', 'Hazelnut', 'both'], default='both')
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True)
    for app in (['Nutella', 'Hazelnut'] if args.host == 'both' else [args.host]):
        if app == 'Hazelnut':
            check(out, app, None, True)
        for guided in (False, True):
            if app == 'Nutella':
                check(out, app, guided, True)
            check(out, app, guided, False)
