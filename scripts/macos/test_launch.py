"""Process-local guard for direct Mac test launches. Never query Launch Services."""
import ctypes
import hashlib
import json
import os
from pathlib import Path
import pwd
import stat


def _path(value, root, *, directory=False, output=False):
    path = Path(value)
    if (not path.is_absolute() or path.resolve() != path or root not in path.parents
            or path.is_symlink()):
        raise RuntimeError(f'Test path must be absolute, unlinked and below {root}: {path}')
    if output and not path.exists() and path.parent.is_dir():
        return path
    if directory:
        if not path.is_dir() or not os.access(path, os.W_OK | os.X_OK):
            raise RuntimeError(f'Missing or unwritable test directory: {path}')
    elif not path.is_file() or path.stat().st_nlink != 1:
        raise RuntimeError(f'Missing or linked test file: {path}')
    return path


def _private(root):
    root = Path(root)
    if (not root.is_absolute() or root.resolve() != root or not root.is_dir() or
            root.stat().st_uid != os.getuid() or root.stat().st_mode & 0o077):
        raise RuntimeError(f'Use an owner-only absolute scratch directory: {root}')
    return root


def _check_tree(root):
    for entry in root.iterdir():
        info = entry.lstat()
        if stat.S_ISDIR(info.st_mode):
            _check_tree(entry)
        elif not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
            raise RuntimeError(f'Disallowed link or special file in test tree: {entry}')


def environment(run):
    """Create a fresh profile or reuse the same private roots on a controlled restart."""
    run = _private(run)
    env = {'PATH': '/usr/bin:/bin', 'DOTNET_CLI_TELEMETRY_OPTOUT': '1'}
    for key, folder in (('HOME', 'home'), ('TMPDIR', 'tmp'), ('HAZEL_DATA', 'profile'),
                        ('HAZEL_SAVE_ROOT', 'saves'), ('XDG_CACHE_HOME', 'cache'),
                        ('NUGET_PACKAGES', 'nuget'), ('CLANG_MODULE_CACHE_PATH', 'modules')):
        path = run/folder
        path.mkdir(mode=0o700, exist_ok=True)
        env[key] = str(_path(path, run, directory=True))
    env['CFFIXED_USER_HOME'] = env['DOTNET_CLI_HOME'] = env['HOME']
    return env


def sandbox_command(argv, denied=(), metal=False):
    # Use the login account, independent of any redirected HOME in the parent.
    owner = Path(pwd.getpwuid(os.getuid()).pw_dir)/'Library/Application Support/Hazel'
    def subpath(path):
        return '(subpath ' + json.dumps(str(Path(path).resolve()), ensure_ascii=False) + ')'
    policy = '(version 1)(allow default)(deny file-read* file-write* ' + subpath(owner) + ')'
    for path in denied:
        policy += '(deny file-read* ' + subpath(path) + ')'
    if metal:
        # System Metal driver compilation is required. Developer compilers are not.
        policy += '(deny process-exec (literal "/usr/bin/xcrun") (regex #"/(metal|metallib|slangc|glslangValidator|spirv-cross)$"))'
        policy += r'(deny file-read* (regex #"\.metal$"))'
    return ['/usr/bin/sandbox-exec', '-p', policy, *map(str, argv)]


def command(executable, expected_sha256, private_root, project, env, args, denied=(), metal=False):
    """Use the digest recorded at build/extraction. Pass env unchanged to Popen."""
    root = _private(private_root)
    exe = _path(executable, root)
    if not os.access(exe, os.X_OK) or hashlib.sha256(exe.read_bytes()).hexdigest() != expected_sha256:
        raise RuntimeError(f'Wrong test executable or build identity: {exe}')
    private = [_path(env.get(key, ''), root, directory=True)
               for key in ('HOME', 'TMPDIR', 'HAZEL_DATA', 'HAZEL_SAVE_ROOT',
                           'XDG_CACHE_HOME', 'NUGET_PACKAGES', 'CLANG_MODULE_CACHE_PATH')]
    if (env.get('CFFIXED_USER_HOME') != env['HOME'] or env.get('DOTNET_CLI_HOME') != env['HOME']
            or len(set(private)) != len(private) or any(set(path.parents) & set(private) for path in private)):
        raise RuntimeError('Missing or overlapping private launch roots')
    for path in private:
        _check_tree(path)
    args = list(map(str, args))
    def option(flag):
        if flag not in args:
            return None
        if args.count(flag) != 1 or args[-1] == flag:
            raise RuntimeError(f'Ambiguous test argument: {flag}')
        return args[args.index(flag) + 1]

    if project is not None:
        project = _path(project, root)
        if project.suffix != '.hproj':
            raise RuntimeError(f'Expected a disposable .hproj: {project}')
        _check_tree(project.parent)
    selected = option('--project')
    if selected is not None and _path(selected, root) != project:
        raise RuntimeError('Test project does not match --project')
    if exe.name.casefold() in ('hazelnut', 'nutella'):
        if exe.name not in ('Hazelnut', 'Nutella'):
            raise RuntimeError('Use the canonical executable spelling')
        if project is None:
            raise RuntimeError('A product test requires a disposable project')
        if selected is None:
            bundled = exe.parent.parent/'Resources/Project'
            if (exe.parent.name != 'MacOS' or list(bundled.glob('*.hproj')) != [project] or
                    (exe.name == 'Hazelnut' and ('--no-restore' in args or any(private[2].iterdir())))):
                raise RuntimeError('Ambiguous bundled project or profile. Use explicit --project')
        if exe.name == 'Hazelnut':
            if selected and '--no-restore' not in args and any(private[2].iterdir()):
                raise RuntimeError('Use --no-restore on editor restart to avoid opening remembered scene paths')
            # Positional descriptors can override the bundled default.
            if any(not a.startswith('--') and a not in (selected, option('--scene')) for a in args):
                raise RuntimeError('Use explicit --project and --scene in editor tests')
    if option('--scene') is not None:
        _path(option('--scene'), root)
    if option('--output') is not None:
        output = Path(option('--output'))
        if exe.name == 'dotnet' and args[0] == 'build':
            if output.exists():
                _check_tree(_path(output, root, directory=True))
            else:
                _path(output, root, output=True)
        else:
            _path(output, root, output=True)
    for key, value in env.items():
        if key.startswith('HAZEL_') and key.endswith('_PROJECT'):
            descriptor = _path(value, root)
            if descriptor != project:
                _check_tree(descriptor.parent)
        if key in ('HAZEL_EDITOR_CAPTURE', 'HAZEL_EDITOR_RECORD', 'HAZEL_TEST_EDITOR_STILL',
                   'HAZEL_CAPTURE_DRAWABLE_DIR'):
            _path(value, root, directory=Path(value).is_dir(), output=True)
    return sandbox_command([exe, *args], denied, metal)


def check_pid(process, executable):
    """Check immediately before native UI inspection, also after every relaunch."""
    path = ctypes.create_string_buffer(4096)
    if (process.poll() is not None or
            ctypes.CDLL('/usr/lib/libproc.dylib').proc_pidpath(process.pid, path, len(path)) <= 0 or
            Path(os.fsdecode(path.value)) != Path(executable) or process.poll() is not None):
        raise RuntimeError('Test process exited or changed executable')


def admit(child, executable, digest, receipt):
    """Wait for SETEXEC to replace our direct child. Never relaunch on a miss."""
    import signal
    import time
    try:
        deadline = time.monotonic() + 15
        path = ctypes.create_string_buffer(4096)
        lib = ctypes.CDLL('/usr/lib/libproc.dylib')
        while child.poll() is None and time.monotonic() < deadline:
            if (lib.proc_pidpath(child.pid, path, len(path)) > 0 and
                    Path(os.fsdecode(path.value)) == executable):
                break
            time.sleep(.002)
        else:
            raise RuntimeError(f'No suspended image for PID {child.pid}')
        check_pid(child, executable)
        # proc_bsdinfo prefix through pbi_ppid, PROC_PIDTBSDINFO.
        info = (ctypes.c_uint32 * 64)()
        size = lib.proc_pidinfo(child.pid, 3, 0, info, ctypes.sizeof(info))
        if size < 20 or (info[1], info[3], info[4]) != (4, child.pid, os.getpid()):
            raise RuntimeError(f'Expected stopped direct child, PID {child.pid}')
        if hashlib.sha256(executable.read_bytes()).hexdigest() != digest:
            raise RuntimeError('Executable changed while launching')
        check_pid(child, executable)
        with receipt.open('a') as stream:
            print(json.dumps(dict(pid=child.pid, parent=os.getpid(), path=str(executable),
                                  sha256=digest, stopped=True, checks=2)), file=stream)
        child.send_signal(signal.SIGCONT)
    except BaseException:
        if child.poll() is None:
            child.kill()
        child.wait()
        raise


def launch(argv, digest, root, project, env, loader, receipt, **kwargs):
    """Run the preflight and existing sandbox together, including extra journey denials."""
    import subprocess
    guard, loader_hash = loader
    if len(argv) < 4 or Path(argv[0]) != Path('/usr/bin/sandbox-exec') or argv[1] != '-p':
        raise RuntimeError('Missing sandbox')
    exe = Path(argv[3])
    checked = command(exe, digest, root, project, env, argv[4:])
    if hashlib.sha256(_path(guard, root).read_bytes()).hexdigest() != loader_hash:
        raise RuntimeError('Wrong suspension helper')
    policy = checked[2] + '(deny network*)' + argv[2].removeprefix('(version 1) (allow default)')
    child = subprocess.Popen([checked[0], '-p', policy, guard, *checked[3:]], env=env, **kwargs)
    admit(child, exe, digest, receipt)
    return child


if __name__ == '__main__':
    # No host launch, no reference to an installed product.
    import subprocess
    import tempfile
    import unittest
    from unittest.mock import patch

    class Guard(unittest.TestCase):
        def test_sandbox(self):
            with tempfile.TemporaryDirectory() as directory:
                root = Path(directory).resolve()
                env = environment(root)
                regular = root/'login/Library/Application Support/Hazel/Hazelnut/session.yaml'
                regular.parent.mkdir(parents=True)
                regular.write_text('sentinel')
                with patch.object(pwd, 'getpwuid') as account:
                    account.return_value.pw_dir = str(root/'login')
                    def run(path):
                        return subprocess.run(sandbox_command(['/usr/bin/touch', path], metal=True),
                                              env=env, capture_output=True, timeout=10)
                    self.assertEqual(run(Path(env['HAZEL_DATA'])/'session.yaml').returncode, 0)
                    before = regular.stat()
                    self.assertNotEqual(run(regular).returncode, 0)
                    self.assertEqual(regular.stat().st_mtime_ns, before.st_mtime_ns)
                    self.assertEqual(regular.read_text(), 'sentinel')

        def test_direct_child(self):
            # Exercise an actual short-lived image and a stale loader without an app.
            import shutil
            with tempfile.TemporaryDirectory() as directory:
                root = Path(directory).resolve()
                env = environment(root)
                guard, helper = root/'suspend', root/'short'
                subprocess.run(sandbox_command(['/usr/bin/clang', '-Wall', '-Werror',
                                                Path(__file__).with_name('test_suspend.c'), '-o', guard]),
                               env=env, check=True)
                shutil.copy('/usr/bin/true', helper)
                pin = hashlib.sha256(helper.read_bytes()).hexdigest()
                loader_pin = hashlib.sha256(guard.read_bytes()).hexdigest()
                argv = ['/usr/bin/sandbox-exec', '-p', '(version 1) (allow default)', helper]
                receipt = root/'receipt'
                with self.assertRaisesRegex(RuntimeError, 'Wrong suspension helper'):
                    launch(argv, pin, root, None, env, (guard, '0'*64), receipt)
                self.assertFalse(receipt.exists())
                child = launch(argv, pin, root, None, env, (guard, loader_pin), receipt)
                try:
                    self.assertEqual(child.wait(timeout=10), 0)
                finally:
                    if child.poll() is None:
                        child.kill()
                        child.wait()
                self.assertEqual(json.loads(receipt.read_text()), dict(
                    pid=child.pid, parent=os.getpid(), path=str(helper), sha256=pin, stopped=True, checks=2))

        def test_preflight(self):
            with tempfile.TemporaryDirectory() as directory:
                root = Path(directory).resolve()
                exe = root/'Hazelnut'
                exe.write_bytes(b'simulated build')
                exe.chmod(0o700)
                digest = hashlib.sha256(exe.read_bytes()).hexdigest()
                project = root/'project/Example.hproj'
                project.parent.mkdir()
                project.touch()
                env = environment(root)
                sentinel = Path(env['HOME'])/'Library/Application Support/Hazel/Hazelnut/session.yaml'
                sentinel.parent.mkdir(parents=True)
                sentinel.write_text('sentinel')
                args = ['--no-restore', '--project', str(project)]
                def launch(variables=env, arguments=args):
                    return command(exe, digest, root, project, variables, arguments)
                self.assertEqual(launch()[3:], [str(exe), *args])
                for key in ('HAZEL_DATA', 'HAZEL_SAVE_ROOT', 'HOME', 'TMPDIR', 'CFFIXED_USER_HOME',
                            'DOTNET_CLI_HOME', 'XDG_CACHE_HOME', 'NUGET_PACKAGES', 'CLANG_MODULE_CACHE_PATH'):
                    broken = env.copy()
                    del broken[key]
                    self.assertRaises(RuntimeError, launch, broken)
                self.assertRaises(RuntimeError, launch, dict(env, HAZEL_DATA=str(root.parent)))
                self.assertRaises(RuntimeError, launch, env, args + args)
                self.assertRaises(RuntimeError, launch, env, ['--project', str(sentinel)])
                link = Path(env['HAZEL_DATA'])/'session.yaml'
                link.symlink_to(sentinel)
                self.assertRaises(RuntimeError, launch)
                link.unlink()
                exe.write_bytes(b'unexpected build')
                self.assertRaises(RuntimeError, launch)
                self.assertEqual(sentinel.read_text(), 'sentinel')

    unittest.main()
