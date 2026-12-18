"""Run the native installed setup journey with a read-only, offline candidate."""
import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time


def run(*arguments, cwd, env=None, log=None):
    print('+', *(str(value) for value in arguments), flush=True)
    subprocess.run(arguments, cwd=cwd, env=env, stdout=log, stderr=subprocess.STDOUT if log else None,
                   check=True, timeout=240)


def sandbox(checkout, readonly=(), hidden=()):
    locations = lambda paths: ' '.join(f'(subpath {json.dumps(str(path.resolve()), ensure_ascii=False)})' for path in paths)
    policy = '(version 1) (allow default) (deny network*)'
    policy += f' (deny file-read* {locations((checkout, *hidden))})'
    if readonly:
        policy += f' (deny file-write* {locations(readonly)})'
    return policy


def private_profile(work):
    env = os.environ.copy()
    for key in ('HAZEL_RESOURCES', 'HAZEL_DOTNET', 'HAZEL_CORAL', 'HAZEL_EDITOR_CAPTURE',
                'HAZEL_EDITOR_RECORD', 'DYLD_LIBRARY_PATH', 'DOTNET_ROOT'):
        env.pop(key, None)
    env.update(HAZEL_DATA=str(work/'Profile'), HAZEL_SAVE_ROOT=str(work/'Saves'), PATH='/usr/bin:/bin')
    return env


def extract(archive, to):
    to.mkdir(parents=True, exist_ok=True)
    run('/usr/bin/ditto', '-x', '-k', archive, to, cwd=to)


def verify_archive(root):
    for line in (root/'SHA256SUMS').read_text(encoding='utf8').splitlines():
        expected, relative = line.split('  ', 1)
        actual = hashlib.sha256((root/relative).read_bytes()).hexdigest()
        if actual != expected:
            raise RuntimeError('Archive inventory mismatch: '+relative)


def editor_journey(checkout, installation, tools, work, backend, evidence):
    app = installation/'Hazelnut.app'
    exe = app/'Contents/MacOS/Hazelnut'
    work.mkdir()
    env = private_profile(work)
    product_profile = private_profile(work/'Pristine')
    policy = sandbox(checkout, (installation, tools))
    for folder in (installation, tools):
        sentinel = folder/'phase4-write-probe'
        result = subprocess.run(['/usr/bin/sandbox-exec', '-p', policy, '/usr/bin/touch', sentinel],
                                cwd=work, capture_output=True, text=True)
        if not result.returncode:
            sentinel.unlink()
            raise RuntimeError('Sandbox did not keep the installation read-only: '+str(folder))
    with (evidence/f'pristine-{backend}.log').open('w') as log:
        run('/usr/bin/sandbox-exec', '-p', policy, exe, '--'+backend, '--no-restore', '--smoke-test',
            cwd=work, env=product_profile, log=log)
        run('/usr/bin/codesign', '--verify', '--deep', '--strict', app, cwd=work, log=log)

    probe = installation/'SetupProbe.app/Contents'
    bin_dir = probe/'MacOS'
    bin_dir.mkdir(parents=True, exist_ok=True)
    binary = bin_dir/'MigrationEditorSmoke'
    if not binary.exists():
        shutil.copy2(checkout/'bin/Release-macos-arm64/MigrationEditorSmoke/MigrationEditorSmoke', binary)
        (probe/'Resources').symlink_to(app/'Contents/Resources', target_is_directory=True)
        run('/usr/bin/codesign', '--force', '--sign', '-', binary, cwd=work)
    link = installation/'HazelAuthoringTools'
    link.unlink(missing_ok=True)
    mismatch = work/'MismatchedTools'
    mismatch.mkdir()
    manifest = json.loads((tools/'authoring-tools.json').read_text())
    (mismatch/'authoring-tools.json').write_text(json.dumps(dict(manifest, editor='different-build')))

    if backend == 'metal':
        env['HAZEL_EDITOR_RECORD'] = str(work/'Native Captures')
    command = ['/usr/bin/sandbox-exec', '-p', policy, binary, '--installed-setup', work, backend]
    print('+', *(str(value) for value in command), flush=True)
    with (evidence/f'installed-{backend}.log').open('w') as log,             subprocess.Popen(command, cwd=work, env=env, stdout=log, stderr=subprocess.STDOUT) as child:
        try:
            deadline = time.monotonic()+250
            for phase, component in (('incompatible', mismatch), ('matched', tools)):
                request = work/f'request-{phase}'
                while not request.exists() and child.poll() is None and time.monotonic() < deadline:
                    time.sleep(.1)
                if not request.exists() or child.poll() is not None:
                    raise RuntimeError(f'{backend}: native setup stopped before {phase} swap; see log')
                link.unlink(missing_ok=True)
                link.symlink_to(component, target_is_directory=True)
                (work/f'done-{phase}').touch()
            if child.wait(timeout=max(1, deadline-time.monotonic())):
                raise RuntimeError(f'{backend}: native setup failed; see installed log')
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
            link.unlink(missing_ok=True)

    if backend == 'metal':
        shutil.copytree(work/'Native Captures', evidence/'native', dirs_exist_ok=True)

    for package in ('Fern', 'Scripted'):
        tag = package+'-macos-arm64-Release'
        archive = work/'Game exports'/(tag+'.zip')
        relocated = work/'Relocated é'/package
        extract(archive, relocated)
        root = relocated/tag
        verify_archive(root)
        player = root/'Nutella.app'
        project = player/'Contents/Resources/Project'
        assemblies = list(project.rglob('*.dll'))
        if (package == 'Fern' and assemblies) or (package == 'Scripted' and not any(
                path.name == 'Scripted.dll' for path in assemblies)):
            raise RuntimeError('Unexpected managed package closure: '+str(assemblies))
        policy = sandbox(checkout, (player,), (installation, tools))
        with (evidence/f'player-{backend}-{package.lower()}.log').open('w') as log:
            run('/usr/bin/codesign', '--verify', '--deep', '--strict', player, cwd=relocated, log=log)
            run('/usr/bin/sandbox-exec', '-p', policy, player/'Contents/MacOS/Nutella', '--'+backend,
                '--smoke-test', cwd=relocated,
                env=private_profile(relocated/'Private'), log=log)


@contextmanager
def installation_root(prefix, keep):
    if keep:
        yield Path(tempfile.mkdtemp(prefix=prefix))
    else:
        with tempfile.TemporaryDirectory(prefix=prefix) as directory:
            yield Path(directory)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--packages', required=True, type=Path)
    parser.add_argument('--evidence', required=True, type=Path)
    parser.add_argument('--backend', action='append', choices=('metal',))
    parser.add_argument("--keep-installation", action="store_true",
                        help="Retain the temporary installation for manual replay")
    args = parser.parse_args()
    checkout = Path(__file__).resolve().parents[2]
    packages, evidence = args.packages.resolve(), args.evidence.resolve()
    evidence.mkdir(parents=True, exist_ok=True)
    # The installation must be outside the checkout denied by the sandbox.
    with installation_root("Hazelnut Phase 4 é ", args.keep_installation) as root:
        qualify(args, checkout, packages, evidence, root)


def qualify(args, checkout, packages, evidence, root):
    (evidence/'installation.txt').write_text(str(root)+'\n')
    editor_tag = 'Hazelnut-macos-arm64-Release'
    tools_tag = 'HazelAuthoringTools-v1-macos-arm64-Release'
    for tag in (editor_tag, tools_tag):
        extract(packages/(tag+'.zip'), root)
    installation = root/editor_tag
    tools = root/tools_tag/'HazelAuthoringTools'
    metadata = json.loads((installation/'Hazelnut.app/Contents/Resources/build.json').read_text())
    manifest = json.loads((tools/'authoring-tools.json').read_text())
    assert metadata['authoring_identity'] == manifest['editor']
    for key in ('platform', 'architecture', 'configuration'):
        assert metadata[key] == manifest[key]
    for backend in args.backend or ('metal',):
        editor_journey(checkout, installation, tools, root/backend, backend, evidence)
    print('PASS: matched read-only installation, offline editor workflows and relocated players in', root)


if __name__ == '__main__':
    main()
