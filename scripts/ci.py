"""Run the same dispatcher and package acceptance commands locally and on Actions."""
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


def dispatch(*args, graphics=False, **env):
    prefix = ['xvfb-run', '-a', '-s', '-screen 0 1600x1000x24 -noreset'] if graphics and hz.SYSTEM == 'linux' else []
    command = [*prefix, sys.executable, hz.ROOT/'scripts/hazel.py', *args]
    report('- Running `python scripts/hazel.py ' + ' '.join(map(str, args)) + '`')
    subprocess.run(command, check=True, env={**os.environ, **env})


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
        subprocess.run(['pkg-config', '--modversion', 'gtk+-3.0', 'gl'], check=True)
    dispatch('setup', '--config', config, '--tests')


def smoke(app, directory, backend, working, project=None, **env):
    command = [directory/(app+hz.EXECUTABLE_SUFFIX), '--smoke-test', '--'+backend]
    if project:
        command += ['--project', project]
    if app == 'Hazelnut':
        command.append('--no-restore')
    if hz.SYSTEM == "linux":
        command = ["xvfb-run", "-a", *command]
    result = subprocess.run(command, cwd=working, timeout=180, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True, errors='replace',
                            env={**(env or os.environ), 'HAZEL_DATA': str(working/'profile'),
                                 'HAZEL_SAVE_ROOT': str(working/'saves')})
    print(result.stdout)
    active = 'Metal 4' if backend == 'metal' else 'OpenGL'
    if result.returncode or 'SMOKE PASS: application teardown completed' not in result.stdout or 'active '+active not in result.stdout:
        raise RuntimeError(f'{app} {backend} smoke failed')
    report(f'- {app} passed explicit {active} startup, presentation and teardown')


def apple(config):
    from internal.game_tests import model_tests
    from internal.testing.projects import snapshot
    model_tests(config)
    # Both product parsers run even on a VM without accelerated drawables.
    with tempfile.TemporaryDirectory() as tmp:
        for app in ('Hazelnut', 'Nutella'):
            binary = hz.binaries(config)/app/app
            result = subprocess.run([binary, '--opengl', '--metal'], cwd=tmp, text=True,
                                    capture_output=True, timeout=30,
                                    env={**os.environ, 'HAZEL_DATA': tmp, 'HAZEL_SAVE_ROOT': tmp})
            message = result.stdout + result.stderr
            if result.returncode != 1 or 'backend' not in message or 'Creating window' in message:
                raise RuntimeError(f'{app} conflicting backend check failed: {message}')
            report(f'- {app} rejected conflicting backend requests before window creation')
    capabilities = subprocess.check_output(['swift', '-Xcc', '-DGL_SILENCE_DEPRECATION', 'scripts/macos/ci_graphics.swift'], text=True)
    report(capabilities + '\nMetalFX execution, visual quality and timing are unqualified.')
    for backend in ('opengl', 'metal'):
        if backend not in capabilities.splitlines():
            report(f'::warning::{backend} accelerated context unavailable. No drawable or rendered product coverage for this backend.')
            continue
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            project = snapshot('Starters/Starter3D', root/'project', 'Starter3D.hproj')
            for app in ('Hazelnut', 'Nutella'):
                smoke(app, hz.binaries(config)/app, backend, root, project)


def test(config):
    args = ['--config', config]
    dispatch('test', *args, '--suite', 'cpu')
    if config == 'Release':
        from internal.branding_checks import check_identity
        check_identity()
    if hz.SYSTEM == 'macos':
        apple(config)
        return
    dispatch('test-games', *args, '--profile', 'software', graphics=True)
    dispatch('test', *args, '--profile', 'software', '--suite', 'graphics', graphics=True)
    dispatch('test', *args, '--profile', 'gl41', '--suite', 'graphics', graphics=True,
             HAZEL_FINAL_UI_PROJECT=str(hz.ROOT/'tests/fixtures/Tutorial/Tutorial.hproj'))


def package(config):
    from internal.preview import publish
    if config != 'Release' or hz.SYSTEM == 'macos':
        raise ValueError('Preview packaging requires Windows or Linux Release')
    dispatch('package')
    for profile in ('software', 'gl41'):
        dispatch('test-packages', '--profile', profile, graphics=True)
    from internal.game_tests import PROJECTS
    for name, project in {**PROJECTS, 'NightFlight': hz.ROOT/'examples/NightFlight/NightFlight.hproj'}.items():
        dispatch('package', '--app', 'Nutella', '--project', project, '--name', name, '--output', 'dist/games')
    for profile in ('software', 'gl41'):
        dispatch('test-games', '--config', config, '--packages', '--profile', profile, graphics=True)
    dispatch('package-tooling')
    publish(smoke, report)


if __name__ == '__main__':
    os.chdir(hz.ROOT)
    phase, configuration = sys.argv[1:]
    try:
        {'build': build, 'test': test, 'package': package}[phase](configuration)
    except Exception as exc:
        report(f'::error::{phase} failed: {exc}')
        raise
