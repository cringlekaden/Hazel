"""Run the same dispatcher and validation commands locally and on Actions."""
import os
from pathlib import Path
import platform
import subprocess
import sys
import tempfile

import hazel as hz


def report(message):
    print(message)
    if 'GITHUB_STEP_SUMMARY' in os.environ:
        with open(os.environ['GITHUB_STEP_SUMMARY'], 'a', encoding='utf8') as summary:
            print(message, file=summary)


def dispatch(*args):
    command = [sys.executable, hz.ROOT/'scripts/hazel.py', *args]
    report('- Running `python scripts/hazel.py ' + ' '.join(map(str, args)) + '`')
    subprocess.run(command, check=True)


def build(config):
    report(f'{platform.platform()} / {platform.machine()} / {config}')
    expected = 'arm64' if hz.SYSTEM == 'macos' else 'x86_64'
    if hz.ARCHITECTURE != expected:
        raise RuntimeError('Unexpected runner architecture')
    if hz.SYSTEM == 'macos':
        for command in (['xcodebuild', '-version'], ['xcrun', '--show-sdk-version'], ['clang', '--version'],
                        [sys.executable, 'tests/macos/sdk_workflow.py']):
            subprocess.run(command, check=True)
    elif hz.SYSTEM == 'windows':
        vs, _ = hz.vs_toolchain()
        report('MSVC ' + str(sorted((vs/'VC/Tools/MSVC').iterdir())[-1]))
        report('Windows SDKs ' + str([p.name for p in (Path(os.environ['ProgramFiles(x86)'])/'Windows Kits/10/Include').iterdir()]))
    else:
        subprocess.run(['g++', '-v'], check=True)
        subprocess.run(['pkg-config', '--modversion', 'gtk+-3.0'], check=True)
    dispatch('setup', '--config', config, '--tests')


def smoke(app, directory, working, project, *, conflict=False):
    import hashlib
    from macos import test_launch

    run = working/app
    run.mkdir(mode=0o700)
    env = test_launch.environment(run)
    binary = directory/app
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    hz.copy_changed(binary, run/app)
    args = ['--smoke-test', '--metal', '--project', project]
    if app == 'Hazelnut':
        args.append('--no-restore')
    if conflict:
        args.append('--automatic')
    else:
        hz.copy_tree(directory/'Resources', run/'Resources')
        if app == 'Hazelnut':
            hz.copy_changed(directory/'HazelProject', run/'HazelProject')
    command = test_launch.command(run/app, digest, working, project, env, args)
    result = subprocess.run(command, cwd=working, timeout=30 if conflict else 180, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, errors='replace', env=env)
    if conflict:
        if result.returncode != 1 or 'backend' not in result.stdout or 'Creating window' in result.stdout:
            raise RuntimeError(f'{app} conflicting backend check failed: {result.stdout}')
        report(f'- {app} rejected conflicting backend requests before window creation')
        return
    print(result.stdout)
    if result.returncode or 'SMOKE PASS: application teardown completed' not in result.stdout or 'active Metal 4' not in result.stdout:
        raise RuntimeError(f'{app} Metal 4 smoke failed')
    report(f'- {app} passed explicit Metal 4 startup, presentation and teardown')


def apple(config):
    # Verify the completed post-build before any test can restage it.
    subprocess.run([sys.executable, 'scripts/macos/verify_shaders.py', '--config', config], check=True)
    subprocess.run([sys.executable, 'scripts/macos/test_launch.py'], check=True)
    subprocess.run([sys.executable, '-m', 'internal.export_archive_checks'], cwd=hz.ROOT/'scripts', check=True)
    from internal.testing.projects import snapshot
    # Both product parsers run even on a VM without accelerated drawables.
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        project = snapshot('Starters/Starter3D', root/'project', 'Starter3D.hproj')
        for app in ('Hazelnut', 'Nutella'):
            smoke(app, hz.binaries(config)/app, root, project, conflict=True)
    capabilities = subprocess.check_output(['swift', 'scripts/macos/ci_graphics.swift'], text=True)
    report(capabilities + '\nMetalFX execution, visual quality and timing are unqualified.')
    if 'metal' not in capabilities.splitlines():
        report('::warning::Metal 4 unavailable. No drawable or rendered product coverage.')
        return
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder).resolve()
        project = snapshot('Starters/Starter3D', root/'project', 'Starter3D.hproj')
        for app in ('Hazelnut', 'Nutella'):
            smoke(app, hz.binaries(config)/app, root, project)


def test(config):
    args = ['--config', config]
    dispatch('test', *args, '--suite', 'cpu')
    if config == 'Release':
        from internal.branding_checks import check_identity
        check_identity()
    from internal.game_tests import model_tests
    model_tests(config)
    if hz.SYSTEM == 'macos':
        apple(config)


if __name__ == '__main__':
    os.chdir(hz.ROOT)
    phase, configuration = sys.argv[1:]
    try:
        {'build': build, 'test': test}[phase](configuration)
    except Exception as exc:
        report(f'::error::{phase} failed: {exc}')
        raise
