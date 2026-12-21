#!/usr/bin/env python3
"""Hazel setup, incremental builds, launch, managed scripts, tests and packaging."""
import argparse
import contextlib
import hashlib
import importlib
import json
import os
from pathlib import Path
import platform
import shlex
import shutil
import subprocess
import tempfile
import sys

ROOT = Path(__file__).resolve().parent.parent
INSTALLED = (ROOT/'authoring-tools.json').is_file()
if INSTALLED:
    sys.dont_write_bytecode = True  # The sealed inventory has no Python caches.
AUTHORING_CACHE = ROOT/'build'
PINS = json.loads((ROOT / 'scripts/internal/toolchain.json').read_text())
from internal import dotnet
from internal.target import host_target
SYSTEM, TARGET = host_target(PINS['targets'])
ARCHITECTURE = TARGET['architecture']
EXECUTABLE_SUFFIX = TARGET['executable_suffix']
MACOS_DEPLOYMENT_TARGET = PINS['targets']['macos']['deployment_target']


def run(args, cwd=ROOT, env=None, **kwargs):
    from internal.child_tools import resolve
    args = [resolve(str(args[0])), *args[1:]]
    print('+', shlex.join(map(str, args)), flush=True)
    return subprocess.run(list(map(str, args)), cwd=cwd, env=env, check=True, **kwargs)


def output(args, **kwargs):
    from internal.child_tools import resolve
    return subprocess.check_output(list(map(str, [resolve(str(args[0])), *args[1:]])), text=True, **kwargs).strip()


def vs_toolchain(require_cpp=True):
    vswhere = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Microsoft Visual Studio/Installer/vswhere.exe'
    if not vswhere.is_file():
        raise RuntimeError('Install Visual Studio 2022 Build Tools with C++ x64/x86 tools and the Windows SDK. The IDE is optional.')
    requirements = ['-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64'] if require_cpp else ['-requires', 'Microsoft.Component.MSBuild']
    location = output([vswhere, '-latest', '-products', '*', *requirements, '-property', 'installationPath'])
    if not location:
        raise RuntimeError('Visual Studio C++ Build Tools were not found by vswhere')
    install = Path(location)
    msbuild = install / 'MSBuild/Current/Bin/MSBuild.exe'
    if not msbuild.is_file():
        raise RuntimeError('Install the MSBuild component of Visual Studio Build Tools')
    return install, msbuild


def macos_toolchain():
    if SYSTEM != 'macos':
        raise RuntimeError('macOS toolchain inspection requested on ' + SYSTEM)
    from internal.macos_toolchain import select
    selected = select(ROOT)
    os.environ['MACOSX_DEPLOYMENT_TARGET'] = MACOS_DEPLOYMENT_TARGET
    sdk = Path(output(['xcrun', '--sdk', 'macosx', '--show-sdk-path']))
    compiler = Path(output(['xcrun', '--sdk', 'macosx', '--find', 'clang']))
    return {
        'developer_directory': str(selected),
        'developer_tools': 'full-xcode' if '.app/Contents/Developer' in str(selected) else 'command-line-tools',
        'sdk_path': str(sdk),
        'sdk_version': output(['xcrun', '--sdk', 'macosx', '--show-sdk-version']),
        'compiler': str(compiler),
        'compiler_version': output([compiler, '--version']).splitlines()[0],
        'xcode_version': output(['xcodebuild', '-version']),
        'first_launch_ready': subprocess.run(['xcodebuild', '-checkFirstLaunchStatus'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0,
    }


def diagnose(report=True):
    host_arch = platform.machine().lower()
    if SYSTEM == 'macos':
        if host_arch not in ('arm64', 'aarch64'):
            raise RuntimeError('Use native arm64 Python on an Apple Silicon Mac. Rosetta and Intel Macs are unsupported.')
        required = ['git', 'make', 'clang', 'clang++', 'ar', 'libtool', 'tar', 'xcrun', 'xcode-select']
    else:
        if host_arch not in ('x86_64', 'amd64'):
            raise RuntimeError('The maintained Windows/Linux targets require x86_64')
        required = ['git'] if SYSTEM == 'windows' else ['git', 'make', 'g++', 'pkg-config', 'ar', 'tar']
    missing = [name for name in required if not shutil.which(name)]
    if missing:
        raise RuntimeError('Missing prerequisites: ' + ', '.join(missing) + '. See docs/getting-started.md prerequisite packages; setup never installs system packages.')
    if SYSTEM == 'windows':
        vs_toolchain()
    elif SYSTEM == 'linux':
        for name in ('gtk+-3.0', 'x11', 'xrandr', 'xinerama', 'xcursor', 'xi', 'uuid'):
            if subprocess.run(['pkg-config', '--exists', name]).returncode:
                raise RuntimeError(f'Missing {name} development files. See the Linux prerequisites in docs/getting-started.md.')
    result = {
        'support_status': 'native macOS development and local ad-hoc packaging (see docs/platforms-and-dependencies.md)' if SYSTEM == 'macos' else 'CPU and managed development; graphics temporarily unavailable',
        'host_system': platform.system(),
        'host_version': platform.mac_ver()[0] if SYSTEM == 'macos' else platform.release(),
        'host_architecture': host_arch,
        'target_system': SYSTEM,
        'target_architecture': ARCHITECTURE,
        'dotnet_sdk_version': PINS['dotnet']['sdk'],
        'dotnet_runtime_version': PINS['dotnet']['runtime'],
        'deployment_target': MACOS_DEPLOYMENT_TARGET if SYSTEM == 'macos' else None,
        'required_tools': {name: shutil.which(name) for name in required},
    }
    if SYSTEM == 'macos': result.update(macos_toolchain())
    if report: print(json.dumps(result, indent=2, sort_keys=True), flush=True)
    return result


def premake():
    owned = ROOT / 'build/tools/premake-core'
    executable = owned / ('bin/release/premake5.exe' if SYSTEM == 'windows' else 'bin/release/premake5')
    if INSTALLED:
        return executable
    if not owned.exists():
        run(['git', 'clone', '--filter=blob:none', 'https://github.com/premake/premake-core.git', owned])
    if output(['git', '-C', owned, 'status', '--porcelain']):
        raise RuntimeError('Project-owned Premake checkout has modifications; preserve them before setup')
    if output(['git', '-C', owned, 'rev-parse', 'HEAD']) != PINS['premake']:
        run(['git', '-C', owned, 'fetch', 'origin', PINS['premake']])
        run(['git', '-C', owned, 'checkout', '--detach', PINS['premake']])
    if not executable.is_file():
        if SYSTEM == 'windows':
            install, _ = vs_toolchain()
            bootstrap = ROOT / 'build/tools/bootstrap-windows.cmd'
            bootstrap.write_text('@echo off\ncall "' + str(install / 'VC/Auxiliary/Build/vcvars64.bat') + '"\nif errorlevel 1 exit /b 1\nnmake -f Bootstrap.mak windows-msbuild PLATFORM=x64 MSDEV=vs2022 PREMAKE_OPTS=--curl-src=none\nexit /b %errorlevel%\n', encoding='utf-8')
            run(['cmd', '/d', '/c', bootstrap], cwd=owned)
        elif SYSTEM == 'linux':
            bootstrap = ROOT / 'build/tools/PremakeBootstrap.mak'
            bootstrap.write_text((owned/'Bootstrap.mak').read_text().replace('-j`getconf _NPROCESSORS_ONLN`', '-j2'))
            run(['make', '-f', bootstrap, 'linux', '-j2', 'PREMAKE_OPTS=--curl-src=none'], cwd=owned)
        else:
            macos_toolchain()
            bootstrap = ROOT / 'build/tools/PremakeBootstrap.mak'
            bootstrap.write_text((owned/'Bootstrap.mak').read_text().replace('-j`getconf _NPROCESSORS_ONLN`', '-j2'))
            env = os.environ.copy()
            env['MACOSX_DEPLOYMENT_TARGET'] = MACOS_DEPLOYMENT_TARGET
            run(['make', '-f', bootstrap, 'osx', '-j2', 'PLATFORM=AARCH64',
                 'PREMAKE_OPTS=--curl-src=none'], cwd=owned, env=env)
    if SYSTEM == 'macos':
        architectures = output(['lipo', '-archs', executable]).split()
        if architectures != ['arm64']:
            raise RuntimeError('Pinned Premake is not a native arm64 executable: ' + ' '.join(architectures))
    return executable


def managed_dependencies():
    dotnet.prepare_sdk(ROOT, SYSTEM, PINS['dotnet'])
    dotnet.prepare_coral(ROOT, PINS['coral'], run)


def dependency_digest():
    digest = hashlib.sha256()
    digest.update(json.dumps(TARGET, sort_keys=True).encode())
    for name in ('build-shader-tools.py', 'shader-workspace.lua', 'generate-shader-inputs.py',
                 'shader-sources.json', 'shader-tools.json', 'shader-tools-compat.h'):
        digest.update(name.encode()); digest.update((ROOT / 'scripts/dependencies' / name).read_bytes())
    return digest.hexdigest()


def dependencies(configuration, generator):
    sdk = ROOT / 'build/dependencies/install' / f'{configuration}-{SYSTEM}-{ARCHITECTURE}'
    try:
        manifest = json.loads((sdk / 'shader-tools.json').read_text())
        pins = json.loads((ROOT / 'scripts/dependencies/shader-tools.json').read_text())
        libraries = [('' if SYSTEM == 'windows' else 'lib') + name + ('.lib' if SYSTEM == 'windows' else '.a') for name in ('shaderc_combined', 'spirv-cross-core', 'spirv-cross-glsl', 'spirv-cross-msl')]
        ready = (manifest['pins'] == pins and manifest['configuration'] == configuration and
                 manifest['system'] == SYSTEM and manifest.get('architecture', 'x86_64') == ARCHITECTURE and manifest['source_status'] == 'clean' and
                 manifest['build_system'] == 'Premake' and manifest.get('build_inputs_sha256') == dependency_digest() and
                 all((sdk / 'lib' / name).is_file() and (sdk / 'lib' / name).stat().st_size > 0 for name in libraries) and
                 all((sdk / 'include' / name).is_file() for name in ('shaderc/shaderc.hpp', 'spirv_cross/spirv_glsl.hpp', 'spirv_cross/spirv_msl.hpp', 'spirv-tools/libspirv.h', 'hazel_shader_toolchain.h')))
        if SYSTEM == 'macos':
            toolchain = macos_toolchain()
            ready = (ready and manifest.get('sdk_version') == toolchain['sdk_version'] and
                     manifest.get('deployment_target') == MACOS_DEPLOYMENT_TARGET and
                     manifest.get('compiler_version') == toolchain['compiler_version'] and
                     manifest.get('compiler') == output(['xcrun','--sdk','macosx','--find','clang++']) and
                     manifest.get('sdk') == toolchain['sdk_path'])
    except (OSError, KeyError, ValueError):
        ready = False
    if not ready:
        command = [sys.executable, ROOT / 'scripts/dependencies/build-shader-tools.py', '--config', configuration, '--jobs', '2', '--premake', generator]
        if SYSTEM == 'windows': command += ['--msbuild', vs_toolchain()[1]]
        run(command)
    else:
        print(f'Using current {configuration} shader dependencies.', flush=True)


def generate_macos(tests=False):
    diagnose(report=False)
    from internal.macos_toolchain import remember
    readiness = subprocess.run(['xcodebuild', '-checkFirstLaunchStatus'])
    if readiness.returncode:
        print('Xcode first-launch status is incomplete; generation can proceed, builds may require owner setup.', flush=True)
    generator = premake()
    managed_dependencies()
    remember(ROOT, Path(os.environ['DEVELOPER_DIR']))
    os.environ['HAZEL_PYTHON'] = sys.executable
    run([generator, *(['--migration-tests','--shader-tools'] if tests else []), 'xcode4'])
    from macos.schemes import generate
    generate(ROOT)


def build(configuration, tests=False, database=False, targets=None):
    from internal.branding import check_art
    check_art(ROOT)
    if SYSTEM == 'macos':
        if database: raise RuntimeError('The Bear database workflow is Linux-only; use Xcode indexing on macOS')
        yaml_tools()
        macos_toolchain()
        dependencies(configuration, premake())
        generate_macos(tests)
        for target in targets or (('MacOSQualification',) if tests else ('Hazelnut', 'Nutella', 'SpriteAssetAudit')):
            run(['xcodebuild', '-workspace', ROOT / 'Hazel.xcworkspace', '-derivedDataPath', ROOT / 'build/DerivedData', '-scheme', target, '-configuration', configuration, '-destination', 'generic/platform=macOS', '-jobs', '2', 'build'])
        # Full setup/build promises a runnable default scheme on every host.
        # Native Xcode phases build ScriptCore/tools; project scripts remain a
        # canonical authoring operation, also available in the editor afterward.
        if not targets: script_build(ROOT/'examples/Platformer/Platformer.hproj',configuration)
        return
    yaml_tools()
    generator = premake()
    managed_dependencies()
    dependencies(configuration, generator)
    os.environ['HAZEL_PYTHON'] = sys.executable
    args = [generator]
    if tests: args += ['--migration-tests', '--shader-tools']
    elif targets: args += ['--shader-tools']
    args += ['vs2022' if SYSTEM == 'windows' else 'gmake']
    run(args)
    if SYSTEM == 'windows':
        command = [vs_toolchain()[1], ROOT / 'Hazel.sln', '/m:2', f'/p:Configuration={configuration}', '/p:Platform=x64', '/verbosity:minimal']
    else:
        command = ['make', f'config={configuration.lower()}', '-j2']
        numbers = tuple(map(int, output(['make', '--version']).splitlines()[0].split()[-1].split('.')[:2]))
        if numbers >= (4, 4): command += ['--jobserver-style=pipe']
    if targets:
        if SYSTEM=='windows':command += ['/t:'+ ';'.join(targets)]
        else:command += list(targets)
    if database:
        if SYSTEM == 'windows': raise RuntimeError('Bear refresh is supported on Linux')
        if not shutil.which('bear'): raise RuntimeError('Install Bear to refresh clangd compiler commands')
        command = ['bear', '--output', ROOT / 'compile_commands.json', '--', *command, '--always-make']
    run(command)
    if database:
        commands = json.loads((ROOT / 'compile_commands.json').read_text())
        recorded = {(Path(item['directory']) / item['file']).resolve() for item in commands}
        for source_root in ('Hazel/src', 'Hazelnut/src', 'Nutella/src'):
            if not any(path.is_relative_to(ROOT / source_root) for path in recorded):
                raise RuntimeError('Bear did not capture compiler commands for ' + source_root)
        print('Refreshed clangd database: ' + str(len(commands)) + ' compiler commands.', flush=True)
    if not targets: script_build(ROOT/'examples/Platformer/Platformer.hproj', configuration)
    apps = [name for name in (targets or ('Hazelnut', 'Nutella', 'HazelProject', 'SpriteAssetAudit'))
            if name in ('Hazelnut', 'Nutella', 'HazelProject', 'SpriteAssetAudit')]
    if apps:stage(configuration, targets=apps)


def copy_changed(source, destination):
    destination.parent.mkdir(parents=True, exist_ok=True)
    if not destination.is_file() or source.read_bytes() != destination.read_bytes():
        shutil.copy2(source, destination)


def copy_tree(source, destination, *, exclude=None):
    for path in source.rglob('*'):
        relative = path.relative_to(source)
        if exclude is not None and relative.is_relative_to(exclude):
            continue
        if path.is_file() and not path.name.endswith('.henv.prepare.lock'):
            copy_changed(path, destination / relative)


def binaries(configuration):
    return ROOT / 'bin' / f'{configuration}-{SYSTEM}-{ARCHITECTURE}'


def stage(configuration, targets=None):
    sdk = dotnet.sdk_path(ROOT)
    base = binaries(configuration)
    for name in targets or ('Hazelnut', 'Nutella', 'HazelProject', 'SpriteAssetAudit'):
        if not (base/name).is_dir():continue
        app = base / name
        resources = app / 'Resources'
        stage_shaders = SYSTEM == 'macos' and name in ('Hazelnut', 'Nutella')
        copy_tree(ROOT / 'Hazel/Resources', resources, exclude='shaders/metal' if stage_shaders else None)
        if stage_shaders:
            from macos.metal_shaders import stage_artifacts
            stage_artifacts(configuration, resources/'shaders/metal')
        if name == 'Hazelnut':
            copy_tree(ROOT / 'Hazelnut/Resources/Icons', app / 'Resources/Icons')
            copy_tree(ROOT / 'Hazelnut/Resources/MaterialStudio/v1', resources / 'MaterialStudio/v1')
            copy_changed(ROOT / 'Hazelnut/Resources/imgui.ini', app / 'Resources/imgui.ini')
            helper=base/'HazelProject'/('HazelProject'+EXECUTABLE_SUFFIX)
            if not helper.is_file(): raise RuntimeError('Build HazelProject before staging native Hazelnut import tools')
            copy_changed(helper,app/helper.name)
        copy_changed(base / 'Hazel-ScriptCore/Hazel-ScriptCore.dll', app / 'Resources/Scripts/Hazel-ScriptCore.dll')
        scripts = app / 'Resources/Scripts'
        for name in ('Coral.Managed.dll', 'Coral.Managed.runtimeconfig.json', 'Coral.Managed.deps.json'):
            copy_changed(base / 'Coral.Managed' / name, scripts / name)
        for source in dotnet.runtime_parts(sdk, SYSTEM, PINS['dotnet']):
            target = scripts / 'dotnet' / source.relative_to(sdk)
            if source.is_dir():
                copy_tree(source, target)
            else:
                copy_changed(source, target)


def script_build(project, configuration, intermediate=None, stage_module=None):
    from internal.authoring import native_contract
    from internal.managed_tools import compile_project, publish_output, trusted_inputs, audit_build
    from internal.packaging import load_project, resolve_owned
    descriptor, config, assets = load_project(project, configuration)
    module = resolve_owned(assets, config['ScriptModulePath'], exists=False)
    if module.name.casefold() == 'hazel-scriptcore.dll':
        raise RuntimeError('ScriptModulePath cannot replace Hazel-ScriptCore.dll')
    native_contract(configuration)
    core = binaries(configuration)/'Hazel-ScriptCore/Hazel-ScriptCore.dll'
    identity = hashlib.sha256(str(descriptor).encode('utf-8')).hexdigest()[:16]
    cache = intermediate if intermediate is not None else AUTHORING_CACHE/'projects'/identity/f'{configuration}-{SYSTEM}-{ARCHITECTURE}'
    cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='compile-', dir=cache) as temporary:
        scripts = assets/'Scripts' if intermediate is not None else trusted_inputs(assets, module, Path(temporary))
        output = compile_project(scripts, core, module.stem, configuration, Path(temporary),
                                 export_root=intermediate.parent if intermediate is not None else None)
        if intermediate is None:
            audit_build(configuration, core, output, module, scripts)
        if stage_module is None:
            publish_output(output, module)
        else:
            # Editor owns activation after rechecking the project, scene and live generation.
            with stage_module.open('xb') as staged:
                staged.write((output/module.name).read_bytes())


@contextlib.contextmanager
def build_lock():
    path = AUTHORING_CACHE / 'tooling.lock'; path.parent.mkdir(parents=True, exist_ok=True)
    with path.open('a+b') as handle:
        if SYSTEM == 'windows':
            import msvcrt
            handle.seek(0); handle.write(b'0'); handle.flush(); handle.seek(0)
            msvcrt.locking(handle.fileno(), msvcrt.LK_LOCK, 1)
        else:
            import fcntl
            fcntl.flock(handle, fcntl.LOCK_EX)
        try: yield
        finally:
            if SYSTEM == 'windows': handle.seek(0); msvcrt.locking(handle.fileno(), msvcrt.LK_UNLCK, 1)
            else: fcntl.flock(handle, fcntl.LOCK_UN)


def yaml_tools():
    # Package tooling owns its Python dependency; no global pip installs.
    target = ROOT / 'build/tools/python'
    sys.path.insert(0, str(target))
    source = target / 'yaml/__init__.py'

    def ready():
        # Tool packages copy from this directory even if the interpreter
        # already provides the same version in site-packages.
        if not source.is_file():
            return False
        try:
            import yaml
        except ImportError:
            return False
        return yaml.__version__ == PINS['pyyaml'] and Path(yaml.__file__).resolve() == source.resolve()

    if ready():
        return
    if INSTALLED:
        raise RuntimeError('Matching PyYAML is missing from installed authoring tools. Reinstall the component.')
    if subprocess.run([sys.executable, '-m', 'pip', '--version'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode:
        raise RuntimeError('Package tooling needs pip to install PyYAML '+PINS['pyyaml']+' locally. Install python3-pip (Ubuntu) / python-pip (Arch) explicitly, then rerun setup.')
    run([sys.executable, '-m', 'pip', 'install', '--disable-pip-version-check', '--target', target, '--upgrade', 'PyYAML==' + PINS['pyyaml']])
    # The directory may have been missing when Python first inspected sys.path.
    # Invalidate that negative lookup before loading the newly installed package.
    for name in list(sys.modules):
        if name == 'yaml' or name.startswith('yaml.'): del sys.modules[name]
    importlib.invalidate_caches()
    if not ready():
        raise RuntimeError('Project-owned PyYAML installation did not provide the pinned version')


def main():
    global AUTHORING_CACHE
    parser = argparse.ArgumentParser(description=(
        'Installed tools support authoring-preflight, script-build and editor-export only. '
        'Put --authoring-cache and an absolute writable folder before the command. '
        'Other commands require a source checkout.' if INSTALLED else __doc__))
    parser.add_argument('--authoring-cache', type=Path, help=argparse.SUPPRESS)
    sub = parser.add_subparsers(dest='action', required=True)
    sub.add_parser('diagnose', help='Report host/target prerequisites without changing the host')
    sub.add_parser('bootstrap-premake', help='Prepare and report the checkout-owned pinned Premake executable')
    sub.add_parser('generate', help='Generate the native macOS Xcode workspace').add_argument('--tests', action='store_true')
    sub.add_parser('open', help='Open the generated macOS workspace in Xcode')
    sub.add_parser('dependencies', help='Prepare checkout-owned native macOS dependencies')
    for action in ('setup', 'build', 'database', 'test'):
        p = sub.add_parser(action)
        p.add_argument('--config', choices=('Debug', 'Release'), default='Debug')
        if action in ('setup', 'build'):p.add_argument('--tests', action='store_true')
        if action == 'build':p.add_argument('--target', action='append', help='Build only named Premake targets and dependencies; repeat for multiple targets')
        if action == 'test': p.add_argument('--profile', choices=('native',), default='native')
        if action == 'test': p.add_argument('--suite',choices=('all','cpu','graphics'),default='all' if SYSTEM=='macos' else 'cpu',help='CPU and graphics partitions together cover all maintained executables; neither alone qualifies all tests')
        if action == 'test':
            choices = None if INSTALLED else [
                record['name'] for record in json.loads((ROOT/'scripts/internal/testing/native-tests.json').read_text())]
            p.add_argument('--only', action='append', choices=choices,
                           help='Run selected maintained regression(s); other tests are not qualified')
    p = sub.add_parser('run'); p.add_argument('app', choices=('Hazelnut', 'Nutella')); p.add_argument('--config', choices=('Debug', 'Release'), default='Debug'); p.add_argument('--project', type=Path); p.add_argument('--inspect-camera', action='store_true', help='Nutella transient perspective inspection'); p.add_argument('--metal-renderer2d', action='store_true', help='Nutella legacy opt-in Metal 4 runtime alias'); p.add_argument('--metal', action='store_true', help='macOS: explicitly select Metal 4 before window creation'); p.add_argument('--automatic', action='store_true', help='Override project backend with platform Automatic policy'); p.add_argument('--no-restore', action='store_true', help='Hazelnut: skip remembered workspace restoration')
    p.add_argument('--fps-limit', choices=('30',), help='Nutella: limit Metal presentation to 30 FPS')
    p = sub.add_parser('script-build', help='Compile saved project scripts with the pinned .NET SDK'); p.add_argument('--stage-module', type=Path, help=argparse.SUPPRESS); p.add_argument('project', type=Path); p.add_argument('--config', choices=('Debug', 'Release'), default='Debug')
    p = sub.add_parser('test-packages'); p.add_argument('--output', type=Path, default=ROOT/'dist'); p.add_argument('--profile', choices=('native',), default='native')
    p.add_argument('--interactive',action='store_true',help='macOS: launch pristine relocated products for human interaction and normal close')
    p.add_argument('--interactive-app',choices=('Hazelnut','Nutella'),help='With --interactive, check only this product desktop; the other remains unexecuted')
    p = sub.add_parser('test-games'); p.add_argument('--config', choices=('Debug','Release'), default='Debug'); p.add_argument('--profile', choices=('native',), default='native'); p.add_argument('--packages', action='store_true'); p.add_argument('--output', type=Path, default=ROOT/'dist/games')
    p = sub.add_parser('authoring-preflight', help='Check native and managed authoring prerequisites'); p.add_argument('--operation', choices=('scripts','export'), default='scripts'); p.add_argument('--config', choices=('Debug','Release'), default='Debug')
    p = sub.add_parser('new-project'); p.add_argument('--name', required=True); p.add_argument('--identifier', required=True); p.add_argument('--destination', type=Path, required=True); p.add_argument('--build-scripts', action='store_true', help='Compile after native creation; build failure retains editable project')
    p = sub.add_parser('editor-export', help='Review or export a saved game for Apple Silicon'); p.add_argument('project', type=Path); p.add_argument('--name', required=True); p.add_argument('--output', type=Path, required=True)
    p.add_argument('--review', type=Path, help='Write a local Build Settings report without building project scripts')
    p.add_argument('--include', action='append', default=[], help='Add one project-relative dynamic asset')
    p.add_argument('--exclude', action='append', default=[], help='Confirm an unused legacy asset')
    p.add_argument('--replace-selection', action='store_true', help='Start from empty explicit decisions')
    p.add_argument('--save-selection', metavar='PLAN_ID', help='Save exactly the reviewed choices')
    p.add_argument('--plan-id', help='Export this saved plan only')
    p = sub.add_parser('package-tooling', help='Package matched Release editor authoring tools')
    p.add_argument('--output', type=Path, default=ROOT/'dist')
    p = sub.add_parser('package', help='Package Mac Release products from a prepared checkout'); p.add_argument('--app', choices=('Hazelnut', 'Nutella', 'all'), default='all'); p.add_argument('--name', help='Archive/directory name for a single application package'); p.add_argument('--project', type=Path, default=ROOT/'examples/Platformer/Platformer.hproj'); p.add_argument('--output', type=Path, default=ROOT/'dist'); p.add_argument('--external-assets', choices=('reject',), default='reject', help='External references must be moved into the project and saved before packaging')
    if sys.argv[1:2] == ['run'] and '--opengl' in sys.argv[2:]:
        parser.error('OpenGL was retired. Use Automatic on a supported native host.')
    args = parser.parse_args()
    if INSTALLED:
        if args.action not in ('script-build', 'editor-export', 'authoring-preflight'):
            raise RuntimeError('Installed tools support authoring-preflight, script-build and editor-export. Use --authoring-cache before the command.')
        if args.authoring_cache is None:
            raise RuntimeError('Supply --authoring-cache with an absolute writable folder')
        from internal.authoring import stage as report_stage
        from internal.installed_authoring import validate_installation
        AUTHORING_CACHE = args.authoring_cache
        report_stage('Checking the installed tools')
        try:
            validate_installation(AUTHORING_CACHE)
            yaml_tools()
        except (OSError, RuntimeError, ValueError):
            print('[authoring-failure] tools', flush=True)
            raise
    if args.action=='test-packages' and args.interactive_app and not args.interactive:
        raise RuntimeError('--interactive-app requires --interactive')
    if args.action in ('package', 'editor-export') and not TARGET['export_supported']:
        raise RuntimeError('Export/package support is not yet implemented for '+SYSTEM+'; script compilation is supported separately')
    if args.action == 'diagnose':
        diagnose(); return
    if args.action == 'bootstrap-premake':
        diagnose(report=False)
        print(premake())
        return
    if args.action in ('generate', 'open', 'dependencies'):
        if SYSTEM != 'macos': raise RuntimeError('Use setup/build for Windows and Linux')
        if args.action == 'dependencies':
            diagnose()
            generator = premake()
            managed_dependencies()
            for config in ('Debug', 'Release'): dependencies(config, generator)
        else:
            # Opening an existing workspace must preserve its generated target
            # set (including --tests) and the owner's local scheme choices.
            if args.action=='generate' or not (ROOT/'Hazel.xcworkspace').is_dir():
                generate_macos(getattr(args, 'tests', False))
            else:macos_toolchain()
            if args.action == 'open': run(['open', '-a', str(Path(os.environ['DEVELOPER_DIR']).parents[1]), ROOT / 'Hazel.xcworkspace'])
        return
    if args.action in ('editor-export','script-build','authoring-preflight') or (args.action=='new-project' and args.build_scripts):
        from internal.authoring import stage as report_stage
        from internal.child_tools import prepare
        exporting = args.action == 'editor-export' or (args.action == 'authoring-preflight' and args.operation == 'export')
        report_stage('Checking host tools')
        try:
            if not INSTALLED and exporting:
                prepare(['git','cmd'] if SYSTEM=='windows' else (['git','make','g++','ar','pkg-config','tar','ldd'] if SYSTEM=='linux' else ['git','make']))
                if SYSTEM == 'windows': vs_toolchain(True)
        except (OSError, RuntimeError, subprocess.SubprocessError):
            print('[authoring-failure] tools', flush=True)
            raise
    if args.action == 'run':
        if SYSTEM != 'macos': raise RuntimeError('Running Hazelnut or Nutella requires Apple Silicon macOS with Metal 4')
        if args.fps_limit and args.app != 'Nutella':
            raise RuntimeError('--fps-limit 30 requires the Metal player')
        if args.no_restore and args.app != 'Hazelnut': raise RuntimeError('--no-restore requires Hazelnut')
        if sum((args.metal, args.metal_renderer2d, args.automatic)) > 1: raise RuntimeError('Select one backend override: --metal or --automatic')
        with build_lock(): stage(args.config)
        exe = binaries(args.config) / args.app / (args.app + ('.exe' if SYSTEM == 'windows' else ''))
        command = [exe]
        if args.metal: command += ['--metal']
        if args.automatic: command += ['--automatic']
        if args.no_restore: command += ['--no-restore']
        if args.fps_limit: command += ['--fps-limit', args.fps_limit]
        if args.metal_renderer2d:
            if args.app != 'Nutella': raise RuntimeError('--metal-renderer2d requires Nutella')
            command += ['--metal-renderer2d']
        if args.inspect_camera:
            if args.app!='Nutella':raise RuntimeError('Use the Inspect camera checkbox during Hazelnut Play')
            command += ['--inspect-camera']
        if args.project: command += (['--project'] if args.app == 'Nutella' else []) + [args.project.resolve()]
        elif args.app == 'Nutella': command += ['--project', ROOT/'examples/Platformer/Platformer.hproj']
        run(command, cwd=Path.cwd())
        return
    if args.action == 'authoring-preflight':
        from internal.authoring import preflight
        preflight(args.operation, args.config)
        return
    # The macOS SDK integration regression invokes this CLI in child processes. Holding
    # the SDK mutation lock in their parent would deadlock those operations.
    with contextlib.nullcontext() if SYSTEM=='macos' and args.action=='test' else build_lock():
        if args.action in ('setup', 'build', 'database'):
            if args.action == 'setup':
                diagnose(); run(['git', 'submodule', 'update', '--init', '--recursive']); yaml_tools()
            build(args.config, getattr(args, 'tests', False), args.action == 'database', getattr(args, 'target', None))
            if args.action == 'setup':
                if SYSTEM == 'macos':
                    print(f'Run the editor with python3 scripts/hazel.py run Hazelnut --config {args.config}\n'
                          'Open the Xcode workspace with python3 scripts/hazel.py open')
                else:
                    print('Ready for CPU and managed development. Graphics are temporarily unavailable on this host.')
        elif args.action == 'new-project':
            from internal.authoring import create_project
            create_project(args.name, args.identifier, args.destination,args.build_scripts)
        elif args.action == 'package-tooling':
            yaml_tools()
            from internal.installed_authoring import package_tools
            package_tools(args.output)
        elif args.action == 'editor-export':
            from internal.export_plan import export_game
            yaml_tools()
            export_game(args.project, args.output, args.name, review=args.review,
                        include=args.include, exclude=args.exclude, replace=args.replace_selection,
                        save=args.save_selection, plan_id=args.plan_id)
        elif args.action == 'script-build':
            from internal.authoring import stage as report_stage, tools_ready, validate_build_tools
            yaml_tools()
            validate_build_tools(args.config)
            tools_ready()
            report_stage('Compiling project scripts')
            script_build(args.project, args.config, stage_module=args.stage_module)
        elif args.action == 'package':
            yaml_tools()
            from internal.packaging import package
            package(args.app, args.project, args.output, args.name)
        elif args.action == 'test-packages':
            from internal.package_tests import package_tests
            package_tests(args.output.resolve(), args.profile,args.interactive,args.interactive_app)
        elif args.action == 'test-games':
            from internal.game_tests import game_tests
            game_tests(args.config,args.profile,args.packages,args.output.resolve())
        elif args.action == 'test':
            from internal.tests import test
            test(args.config, args.profile, args.suite, args.only)


if __name__ == '__main__':
    # Canonical helpers import hazel. Share this invocation's writable cache
    # and selected installation state with them when entered as a script.
    sys.modules['hazel'] = sys.modules[__name__]
    try: main()
    except (RuntimeError, OSError, subprocess.CalledProcessError) as error:
        print('Hazel: ' + str(error), file=sys.stderr); sys.exit(1)
