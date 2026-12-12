"""Native content creation frontend; Python remains for compiler/package operations."""
from pathlib import Path
import os
import subprocess
import hazel as hz


def native_generator(configuration=None):
    # Only binaries in this explicitly selected SDK, in a fixed bounded order.
    for selected in ((configuration,) if configuration else ('Debug', 'Release')):
        path = hz.binaries(selected) / 'HazelProject' / ('HazelProject' + hz.EXECUTABLE_SUFFIX)
        if path.is_file(): return path
    raise RuntimeError('SDK native HazelProject generator is missing; run SDK setup/build. '
                       'No duplicate Python template fallback is provided.')


def native_contract(configuration='Debug'):
    prefix = hz.mono_prefix()
    env = os.environ.copy()
    if hz.SYSTEM == 'linux':
        env['LD_LIBRARY_PATH'] = str(prefix / 'lib')
    probe = subprocess.run([str(native_generator(configuration)), '--contract'], cwd=hz.ROOT, env=env,
                           capture_output=True, text=True, encoding='utf-8', timeout=10)
    if probe.returncode or probe.stdout.strip() != 'HAZEL_AUTHORING_CONTRACT=1':
        raise RuntimeError('Incompatible native generator contract; rebuild matching SDK tools')
    audit = hz.binaries(configuration) / 'PackageAudit/PackageAudit.exe'
    core = hz.binaries(configuration) / 'Hazel-ScriptCore/Hazel-ScriptCore.dll'
    if not audit.is_file() or not core.is_file():
        raise RuntimeError('Missing ' + configuration + ' ScriptCore/contract validator; '
                           'build matching SDK tools')
    # mono_command ends in mcs.exe: this probe uses the runtime, not the compiler.
    runtime = hz.mono_command(prefix)[:-1]
    probe = subprocess.run(list(map(str, [*runtime, audit, '--core-contract', core])),
                           cwd=hz.ROOT, env=env, capture_output=True, text=True,
                           encoding='utf-8', timeout=15)
    if probe.returncode or 'HAZEL_SCRIPTCORE_CONTRACT=1' not in probe.stdout:
        raise RuntimeError(probe.stderr.strip() or
                           'Incompatible ScriptCore API contract; rebuild matching SDK tools')
    return prefix


def create_project(name, technical, destination, build=False):
    destination = destination.resolve()
    env = os.environ.copy()
    if hz.SYSTEM == 'linux':
        env['LD_LIBRARY_PATH'] = str(hz.mono_prefix() / 'lib')
    command = [native_generator(), 'create', '--name', name, '--identifier', technical,
               '--destination', destination, '--templates', hz.ROOT / 'Hazel/Resources/Templates']
    result = subprocess.run(list(map(str, command)), cwd=hz.ROOT, env=env,
                            capture_output=True, text=True, encoding='utf-8', timeout=30)
    if result.returncode:
        raise RuntimeError(result.stderr.strip() or 'Native project creation failed')
    print(result.stdout, end='', flush=True)
    descriptor = destination / (technical + '.hproj')
    if build:
        # Creation remains published/editable if compilation fails.
        hz.script_build(descriptor, 'Debug')
    return descriptor


def stage(message):
    print('[authoring] ' + message, flush=True)


def tools_ready():
    print('[authoring-ready]', flush=True)


def validate_build_tools(configuration):
    from internal.child_tools import prepare
    stage('Checking script build tools')
    try:
        prepare(['cmd'] if hz.SYSTEM == 'windows' else ['make'])
        preflight('scripts', configuration)
    except (OSError, RuntimeError, subprocess.SubprocessError):
        print('[authoring-failure] tools', flush=True)
        raise


def preflight(operation, configuration='Debug'):
    if operation == 'export' and not hz.TARGET['export_supported']:
        raise RuntimeError('Export/package support is not yet implemented for '+hz.SYSTEM+'; script compilation is supported. Use --operation scripts.')
    prefix = native_contract(configuration)
    if hz.SYSTEM=='windows':
        hz.vs_toolchain(operation=='export' and not hz.INSTALLED)
        targeting=Path(os.environ.get('ProgramFiles(x86)','C:/Program Files (x86)'))/'Reference Assemblies/Microsoft/Framework/.NETFramework/v4.7.2/mscorlib.dll'
        if not targeting.is_file(): raise RuntimeError('Install .NET Framework 4.7.2 targeting pack for script builds')
    else:
        # native_contract resolved this complete SDK once, through mono_prefix.
        # Never re-check unrelated local/system candidates after honoring an override.
        required=('lib/mono/4.5/mcs.exe','lib/mono/4.7.2-api/mscorlib.dll')
        missing=[name for name in required if not (prefix/name).is_file()]
        if missing:
            raise RuntimeError('Mono compiler SDK incomplete at '+str(prefix)+': missing '+
                               ', '.join(missing)+'. Select a complete HAZEL_MONO_SDK; precompiled Play uses only the runtime.')
    if not (hz.binaries(configuration)/'Hazel-ScriptCore/Hazel-ScriptCore.dll').is_file():
        raise RuntimeError('SDK '+configuration+' ScriptCore is missing. Build matching SDK products first.')
    premake=hz.ROOT/'build/tools/premake-core/bin/release'/('premake5'+hz.EXECUTABLE_SUFFIX)
    if not premake.is_file(): raise RuntimeError('SDK Premake is missing. Run SDK setup before editor builds.')
    if operation=='export' and not hz.INSTALLED: hz.diagnose()
    print('READY: Python, configured SDK, Premake and script compiler'+(' and host native compiler' if operation=='export' else '')+' available.',flush=True)
