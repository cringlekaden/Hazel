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
import urllib.request

ROOT = Path(__file__).resolve().parent.parent
INSTALLED = (ROOT/'authoring-tools.json').is_file()
AUTHORING_CACHE = ROOT/'build'
PINS = json.loads((ROOT / 'scripts/internal/toolchain.json').read_text())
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
        raise RuntimeError('Install Visual Studio 2022 Build Tools with C++ x64/x86 tools, Windows SDK and .NET 4.7.2 targeting pack. The IDE is optional.')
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
            raise RuntimeError('Native macOS feasibility requires an arm64 host; Rosetta/x86_64 is not supported')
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
        framework = Path(os.environ.get('ProgramFiles(x86)', 'C:/Program Files (x86)')) / 'Reference Assemblies/Microsoft/Framework/.NETFramework/v4.7.2/mscorlib.dll'
        if not framework.is_file():
            raise RuntimeError('Install .NET Framework 4.7.2 Developer/Targeting Pack')
    elif SYSTEM == 'linux':
        for name in ('gtk+-3.0', 'x11', 'xrandr', 'xinerama', 'xcursor', 'xi', 'gl', 'uuid'):
            if subprocess.run(['pkg-config', '--exists', name]).returncode:
                raise RuntimeError(f'Missing {name} development files. See docs/getting-started.md Ubuntu/Arch prerequisite commands.')
    result = {
        'support_status': 'native macOS development and local ad-hoc packaging (see docs/platforms-and-dependencies.md)' if SYSTEM == 'macos' else 'maintained',
        'host_system': platform.system(),
        'host_version': platform.mac_ver()[0] if SYSTEM == 'macos' else platform.release(),
        'host_architecture': host_arch,
        'target_system': SYSTEM,
        'target_architecture': ARCHITECTURE,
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


def mono_prefix():
    if SYSTEM == 'windows':
        return ROOT / 'Hazel/vendor/mono'
    if INSTALLED:
        return ROOT/'Mono'
    explicit = os.environ.get('HAZEL_MONO_SDK')
    if SYSTEM == 'macos':
        selection = ROOT / 'build/tools/macos-toolchain.json'
        if not explicit and selection.is_file():
            remembered = json.loads(selection.read_text()).get('mono_sdk')
            if remembered: explicit = str(ROOT / remembered)
        prefix = Path(explicit).resolve() if explicit else ROOT / 'build/dependencies/mono/macos-arm64/sdk'
        if prefix == ROOT / 'build/dependencies/mono/macos-arm64/sdk':
            run([sys.executable, ROOT / 'scripts/macos/prepare-mono-sdk.py'])
        required = ['bin/mono', 'include/mono-2.0/mono/jit/jit.h', 'lib/libmonosgen-2.0.dylib',
                    'lib/mono/4.5/mscorlib.dll', 'lib/mono/4.5/mcs.exe',
                    'lib/mono/4.7.2-api/mscorlib.dll', 'etc/mono/config']
        missing = [name for name in required if not (prefix / name).is_file()]
        if missing:
            raise RuntimeError('Native macOS Mono feasibility SDK is incomplete: ' + str(prefix) +
                               '; missing ' + ', '.join(missing) +
                               '. Produce the pinned local candidate before application setup.')
        return prefix
    if explicit:
        prefix = Path(explicit).resolve()
    else:
        local = ROOT / 'build/dependencies/mono/linux/usr'
        prefix = local if local.is_dir() else Path('/usr')
    required = ['bin/mono', 'include/mono-2.0/mono/jit/jit.h', 'lib/libmonosgen-2.0.so',
                'lib/mono/4.5/mscorlib.dll', 'lib/mono/4.5/mcs.exe', 'lib/mono/4.7.2-api/mscorlib.dll']
    if all((prefix / name).is_file() for name in required):
        return prefix
    if prefix != Path('/usr') or explicit:
        missing = [name for name in required if not (prefix / name).is_file()]
        raise RuntimeError('Incomplete Mono SDK ' + str(prefix) + ': missing ' + ', '.join(missing) + '. Select a complete SDK with HAZEL_MONO_SDK.')
    # Arch/CachyOS may no longer offer Mono. Bootstrap the recorded, checksum
    # pinned SDK in this checkout only; never alter /usr or use administrator access.
    if not shutil.which('bsdtar'):
        raise RuntimeError('Mono SDK unavailable. Install mono-devel (Ubuntu), or libarchive bsdtar (Arch) for the isolated pinned SDK. HAZEL_MONO_SDK may select an existing SDK.')
    pin = json.loads((ROOT / 'scripts/dependencies/mono.json').read_text())['linux_local']
    archive = ROOT / 'build/downloads' / pin['package']
    archive.parent.mkdir(parents=True, exist_ok=True)
    if not archive.exists():
        urllib.request.urlretrieve(pin['url'], archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != pin['sha256']:
        raise RuntimeError('Pinned Mono SDK checksum mismatch')
    destination = ROOT / 'build/dependencies/mono/linux'
    destination.mkdir(parents=True, exist_ok=True)
    run(['bsdtar', '-xf', archive, '-C', destination])
    return mono_prefix()


def mono_command(prefix):
    if SYSTEM == 'windows':
        return []
    config = prefix / 'etc/mono/config' if SYSTEM == 'macos' or INSTALLED else ((prefix / '../etc/mono/config').resolve() if prefix != Path('/usr') else Path('/etc/mono/config'))
    return [prefix / 'bin/mono', '--config', config, prefix / 'lib/mono/4.5/mcs.exe']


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
    prefix = mono_prefix()
    remember(ROOT, Path(os.environ['DEVELOPER_DIR']), prefix)
    os.environ['HAZEL_PYTHON'] = sys.executable
    run([generator, '--mono-root=' + str(prefix), *(['--migration-tests','--shader-tools'] if tests else []), 'xcode4'])
    from macos.schemes import generate
    generate(ROOT)


def build(configuration, tests=False, database=False, targets=None):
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
        if not targets: script_build(ROOT/'examples/VesperPost/VesperPost.hproj',configuration)
        return
    yaml_tools()
    generator = premake()
    prefix = mono_prefix()
    dependencies(configuration, generator)
    args = [generator]
    if SYSTEM == 'linux': args += [f'--mono-root={prefix}']
    if tests: args += ['--migration-tests', '--shader-tools']
    elif targets: args += ['--shader-tools']
    args += ['vs2022' if SYSTEM == 'windows' else 'gmake']
    run(args)
    if SYSTEM == 'windows':
        command = [vs_toolchain()[1], ROOT / 'Hazel.sln', '/m:2', f'/p:Configuration={configuration}', '/p:Platform=x64', '/verbosity:minimal']
    else:
        command = ['make', f'config={configuration.lower()}', '-j2', 'CSC=' + shlex.join(map(str, [*mono_command(prefix), '-sdk:4.7.2']))]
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
    if not targets: script_build(ROOT/'examples/VesperPost/VesperPost.hproj', configuration)
    apps = [name for name in (targets or ('Hazelnut', 'Nutella', 'HazelProject', 'SpriteAssetAudit'))
            if name in ('Hazelnut', 'Nutella', 'HazelProject', 'SpriteAssetAudit')]
    if apps:stage(configuration, prefix, apps)


def copy_changed(source, destination):
    destination.parent.mkdir(parents=True, exist_ok=True)
    if not destination.is_file() or source.read_bytes() != destination.read_bytes():
        shutil.copy2(source, destination)


def copy_tree(source, destination):
    for path in source.rglob('*'):
        if path.is_file() and not path.name.endswith('.henv.prepare.lock'):
            copy_changed(path, destination / path.relative_to(source))


def binaries(configuration):
    return ROOT / 'bin' / f'{configuration}-{SYSTEM}-{ARCHITECTURE}'


def development_link(target, source):
    if target.is_symlink():
        if target.resolve() == source.resolve(): return
        target.unlink()
    elif target.exists():
        raise RuntimeError('Preserve or move unexpected development runtime directory/file before staging: ' + str(target))
    target.symlink_to(source, target_is_directory=source.is_dir())


def stage(configuration, prefix=None, targets=None):
    prefix = prefix or mono_prefix()
    base = binaries(configuration)
    for name in targets or ('Hazelnut', 'Nutella', 'HazelProject', 'SpriteAssetAudit'):
        if not (base/name).is_dir():continue
        app = base / name
        copy_tree(ROOT / 'Hazel/Resources', app / 'Resources')
        if name == 'Hazelnut':
            copy_tree(ROOT / 'Hazelnut/Resources/Icons', app / 'Resources/Icons')
            copy_changed(ROOT / 'Hazelnut/Resources/imgui.ini', app / 'Resources/imgui.ini')
            helper=base/'HazelProject'/('HazelProject'+EXECUTABLE_SUFFIX)
            if not helper.is_file(): raise RuntimeError('Build HazelProject before staging native Hazelnut import tools')
            copy_changed(helper,app/helper.name)
        copy_changed(base / 'Hazel-ScriptCore/Hazel-ScriptCore.dll', app / 'Resources/Scripts/Hazel-ScriptCore.dll')
        # Development runtime is staged with the same roots as distribution.
        if SYSTEM == 'windows':
            copy_tree(ROOT / 'Hazelnut/mono/lib', app / 'mono/lib')
            copy_changed(ROOT / 'scripts/internal/mono-windows.config', app / 'mono/etc/mono/config')
        else:
            mono = app / 'mono'; mono.mkdir(exist_ok=True)
            for target, source in ((mono / 'lib', prefix / 'lib'), (mono / 'etc', prefix / 'etc' if SYSTEM == 'macos' else ((prefix / '../etc').resolve() if prefix != Path('/usr') else Path('/etc')))):
                development_link(target,source)
            lib = app / 'lib'; lib.mkdir(exist_ok=True)
            for source in (prefix / 'lib').glob('libmono*.so*'):
                target = lib / source.name
                development_link(target,source.resolve())


def script_build(project, configuration, intermediate=None):
    from internal.packaging import load_project
    descriptor, config, assets = load_project(project, configuration)
    scripts = assets / 'Scripts'
    if not (scripts / 'premake5.lua').is_file():
        raise RuntimeError('Project needs Assets/Scripts/premake5.lua; see the bundled example')
    from internal.authoring import native_contract
    prefix = native_contract(configuration)
    generator = premake()
    env = os.environ.copy()
    if INSTALLED and SYSTEM == 'linux':
        env['LD_LIBRARY_PATH'] = str(prefix/'lib')
    core = binaries(configuration) / 'Hazel-ScriptCore/Hazel-ScriptCore.dll'
    identity = hashlib.sha256(str(descriptor).encode('utf-8')).hexdigest()[:16]
    compiled = intermediate if intermediate is not None else AUTHORING_CACHE/'projects'/identity/f'{configuration}-{SYSTEM}-{ARCHITECTURE}'
    compiled.mkdir(parents=True, exist_ok=True)
    # The bundled/native project contract uses this objdir. Premake's pinned
    # gmake C# response-file rule lacks an order-only directory prerequisite;
    # on a cold parallel build its recipe can run before mkdir. Prepare the
    # SDK-owned directory without changing vendor pins or serializing make.
    (compiled/'Intermediates'/configuration).mkdir(parents=True, exist_ok=True)
    if not core.is_file(): raise RuntimeError('Build Hazel first to supply Hazel-ScriptCore')
    # Older host Make can treat an edit in the same second as the last build
    # as unchanged. Use the authored source inventory to invalidate the build.
    sources = {path.relative_to(scripts).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
               for path in sorted((scripts/'Source').rglob('*.cs')) if path.is_file()}
    inputs = {'core': hashlib.sha256(core.read_bytes()).hexdigest(),
              'project': hashlib.sha256((scripts/'premake5.lua').read_bytes()).hexdigest(),
              'sources': sources}
    stamp = compiled/'.hazel-script-build.json'
    try: rebuild = json.loads(stamp.read_text()) != inputs
    except (OSError, ValueError): rebuild = True
    env['HAZEL_SCRIPTCORE'] = core.as_posix()
    env['HAZEL_SCRIPT_OUTPUT'] = compiled.as_posix()
    with contextlib.ExitStack() as local_paths:
        if SYSTEM != 'windows':
            # Pinned gmake C# emits unquoted output paths and assembly references.
            # Hand Premake paths relative to its script directory even when the
            # installed editor, project and writable cache live on different volumes.
            intermediates = scripts/'Intermediates'
            intermediates.mkdir(exist_ok=True)
            aliases = Path(local_paths.enter_context(tempfile.TemporaryDirectory(prefix='.hazel-', dir=intermediates)))
            (aliases/'Output').symlink_to(compiled, target_is_directory=True)
            shutil.copyfile(core, aliases/core.name)
            env['HAZEL_SCRIPTCORE'] = (aliases/core.name).as_posix()
            env['HAZEL_SCRIPT_OUTPUT'] = (aliases/'Output').as_posix()
        run([generator, 'vs2022' if SYSTEM == 'windows' else 'gmake'], cwd=scripts, env=env)
        if SYSTEM == 'windows':
            command = [vs_toolchain(False)[1], scripts / ((config.get('ScriptProject') or config['Name']) + '.sln'), '/m:2', f'/p:Configuration={configuration}', '/p:Platform=x64']
            if rebuild: command += ['/t:Rebuild']
        else:
            command = ['make', f'config={configuration.lower()}', '-j2', 'CSC=' + shlex.join(map(str, [*mono_command(prefix), '-sdk:4.7.2']))]
            # Premake's C# Makefile does not make an external HintPath DLL a target
            # prerequisite. API/build-definition changes must invalidate this output.
            if rebuild: command += ['--always-make']
        run(command, cwd=scripts, env=env)
    module = assets / config['ScriptModulePath'].replace('\\', '/')
    if not (compiled/module.name).is_file():
        raise RuntimeError('Project Premake must honor HAZEL_SCRIPT_OUTPUT and produce ' + module.name + '; see the example')
    stamp.write_text(json.dumps(inputs, sort_keys=True)+'\n')
    for symbols in (module.with_suffix('.pdb'), module.with_name(module.name+'.mdb')):
        if symbols.is_file() and not (compiled/symbols.name).is_file(): symbols.unlink()
    # Stage symbols/dependencies first, then atomically replace the module. The
    # live editor's watcher cannot observe a partly copied assembly.
    files = sorted(compiled.iterdir(), key=lambda path: path.name==module.name)
    for source in files:
        if not source.is_file() or source.name=='Hazel-ScriptCore.dll': continue
        if source.suffix not in ('.dll','.pdb','.mdb','.config'): continue
        destination=module.parent/source.name;destination.parent.mkdir(parents=True,exist_ok=True)
        data=source.read_bytes()
        if destination.is_file() and destination.read_bytes()==data:
            if destination.stat().st_mode != source.stat().st_mode: shutil.copymode(source,destination)
            continue
        temporary=None
        try:
            with tempfile.NamedTemporaryFile(prefix=destination.name+'.',dir=destination.parent,delete=False) as handle:
                temporary=Path(handle.name);handle.write(data)
            shutil.copymode(source,temporary)
            os.replace(temporary,destination)
        finally:
            if temporary and temporary.exists(): temporary.unlink()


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
    try:
        import yaml
        if yaml.__version__ == PINS['pyyaml']: return
    except ImportError: pass
    if INSTALLED:
        raise RuntimeError('Matching PyYAML is missing from installed authoring tools. Reinstall the component.')
    if subprocess.run([sys.executable, '-m', 'pip', '--version'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode:
        raise RuntimeError('Package tooling needs Python pip or PyYAML '+PINS['pyyaml']+'. Install python3-pip (Ubuntu) / python-pip (Arch) explicitly, then rerun setup.')
    run([sys.executable, '-m', 'pip', 'install', '--disable-pip-version-check', '--target', target, '--upgrade', 'PyYAML==' + PINS['pyyaml']])
    # The directory may have been missing when Python first inspected sys.path.
    # Invalidate that negative lookup before loading the newly installed package.
    for name in list(sys.modules):
        if name == 'yaml' or name.startswith('yaml.'): del sys.modules[name]
    importlib.invalidate_caches()
    import yaml
    if yaml.__version__ != PINS['pyyaml']:
        raise RuntimeError('Project-owned PyYAML installation did not provide the pinned version')


def main():
    global AUTHORING_CACHE
    parser = argparse.ArgumentParser(description=__doc__)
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
        if action == 'test': p.add_argument('--profile', choices=('native','gl41','software'), default='software' if SYSTEM=='windows' else 'native')
        if action == 'test': p.add_argument('--suite',choices=('all','cpu','graphics'),default='all',help='CPU and graphics partitions together cover all maintained executables; neither alone qualifies all tests')
        if action == 'test':
            choices = None if INSTALLED else [
                record['name'] for record in json.loads((ROOT/'scripts/internal/testing/native-tests.json').read_text())]
            p.add_argument('--only', action='append', choices=choices,
                           help='Run selected maintained regression(s); other tests are not qualified')
    p = sub.add_parser('run'); p.add_argument('app', choices=('Hazelnut', 'Nutella')); p.add_argument('--config', choices=('Debug', 'Release'), default='Debug'); p.add_argument('--project', type=Path); p.add_argument('--inspect-camera', action='store_true', help='Nutella transient perspective inspection'); p.add_argument('--metal-renderer2d', action='store_true', help='Nutella legacy opt-in Metal 4 runtime alias'); p.add_argument('--metal', action='store_true', help='macOS: explicitly select Metal 4 before window creation'); p.add_argument('--opengl', action='store_true', help='Explicit OpenGL override before window creation'); p.add_argument('--automatic', action='store_true', help='Override project backend with platform Automatic policy'); p.add_argument('--no-restore', action='store_true', help='Hazelnut: skip remembered workspace restoration')
    p.add_argument('--fps-limit', choices=('30',), help='Nutella: limit Metal presentation to 30 FPS')
    p = sub.add_parser('script-build'); p.add_argument('project', type=Path); p.add_argument('--config', choices=('Debug', 'Release'), default='Debug')
    p = sub.add_parser('test-packages'); p.add_argument('--output', type=Path, default=ROOT/'dist'); p.add_argument('--profile', choices=('native','gl41','software'), default='software' if SYSTEM=='windows' else 'native')
    p.add_argument('--interactive',action='store_true',help='macOS: launch pristine relocated products for human interaction and normal close')
    p.add_argument('--interactive-app',choices=('Hazelnut','Nutella'),help='With --interactive, check only this product desktop; the other remains unexecuted')
    p = sub.add_parser('test-games'); p.add_argument('--config', choices=('Debug','Release'), default='Debug'); p.add_argument('--profile', choices=('native','gl41','software'), default='software' if SYSTEM=='windows' else 'native'); p.add_argument('--packages', action='store_true'); p.add_argument('--output', type=Path, default=ROOT/'dist/games')
    p = sub.add_parser('authoring-preflight'); p.add_argument('--operation', choices=('scripts','export'), default='scripts'); p.add_argument('--config', choices=('Debug','Release'), default='Debug')
    p = sub.add_parser('new-project'); p.add_argument('--name', required=True); p.add_argument('--identifier', required=True); p.add_argument('--destination', type=Path, required=True); p.add_argument('--build-scripts', action='store_true', help='Compile after native creation; build failure retains editable project')
    p = sub.add_parser('editor-export'); p.add_argument('project', type=Path); p.add_argument('--name', required=True); p.add_argument('--output', type=Path, required=True)
    p = sub.add_parser('package-tooling', help='Package matched Release editor authoring tools')
    p.add_argument('--output', type=Path, default=ROOT/'dist')
    p = sub.add_parser('package'); p.add_argument('--app', choices=('Hazelnut', 'Nutella', 'all'), default='all'); p.add_argument('--name', help='Archive/directory name for a single application package'); p.add_argument('--project', type=Path, default=ROOT/'examples/VesperPost/VesperPost.hproj'); p.add_argument('--output', type=Path, default=ROOT/'dist'); p.add_argument('--external-assets', choices=('reject',), default='reject', help='External references must be moved into the project and saved before packaging')
    args = parser.parse_args()
    if INSTALLED:
        if args.action not in ('script-build', 'editor-export', 'authoring-preflight'):
            raise RuntimeError('This authoring installation supplies script-build and editor-export')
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
            mono_prefix()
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
            elif not INSTALLED and args.action != 'script-build':
                prepare(['git','cmd'] if SYSTEM=='windows' else ['git','make'])
        except (OSError, RuntimeError, subprocess.SubprocessError):
            print('[authoring-failure] tools', flush=True)
            raise
    if args.action == 'run':
        if args.fps_limit and (args.app != 'Nutella' or SYSTEM != 'macos' or args.opengl):
            raise RuntimeError('--fps-limit 30 requires the Metal player')
        if args.metal and SYSTEM != 'macos': raise RuntimeError('--metal requires native Apple Silicon macOS')
        if args.no_restore and args.app != 'Hazelnut': raise RuntimeError('--no-restore requires Hazelnut')
        if sum((args.metal, args.metal_renderer2d, args.opengl, args.automatic)) > 1: raise RuntimeError('Select one backend override: --metal, --opengl or --automatic')
        with build_lock(): stage(args.config)
        exe = binaries(args.config) / args.app / (args.app + ('.exe' if SYSTEM == 'windows' else ''))
        command = [exe]
        if args.metal: command += ['--metal']
        if args.opengl: command += ['--opengl']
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
        elif args.app == 'Nutella': command += ['--project', ROOT/'examples/VesperPost/VesperPost.hproj']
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
                print('Ready. python scripts/hazel.py run Hazelnut\nHazelnut restores the last project; --project explicitly selects one.')
                print('Use hazel.py open for the generated Xcode workspace.' if SYSTEM=='macos' else 'F5: copy scripts/internal/vscode/'+SYSTEM+'/ templates into .vscode.')
        elif args.action == 'new-project':
            from internal.authoring import create_project
            create_project(args.name, args.identifier, args.destination,args.build_scripts)
        elif args.action == 'package-tooling':
            yaml_tools()
            from internal.installed_authoring import package_tools
            package_tools(args.output)
        elif args.action == 'editor-export':
            from internal.authoring import stage as report_stage
            from internal.packaging import package, prepared_export_project
            yaml_tools()
            if not INSTALLED:
                report_stage('Preparing the standalone runtime')
                build('Release',targets=('Nutella','Hazel-ScriptCore','PackageAudit','SpriteAssetAudit','HazelProject'))
            with prepared_export_project(args.project, args.output.resolve()) as project:
                report_stage('Validating and packaging the game')
                if INSTALLED:
                    from internal.installed_authoring import export_installed
                    export_installed(project, args.output, args.name)
                else:
                    package('Nutella', project, args.output, args.name)
        elif args.action == 'script-build':
            from internal.authoring import stage as report_stage, tools_ready, validate_build_tools
            yaml_tools()
            validate_build_tools(args.config)
            tools_ready()
            report_stage('Compiling project scripts')
            script_build(args.project, args.config)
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
