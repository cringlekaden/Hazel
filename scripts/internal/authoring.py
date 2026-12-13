"""Native content creation frontend; Python remains for compiler/package operations."""
import os
import subprocess
import hazel as hz
from internal.managed_tools import metadata_audit


def native_environment():
    env = os.environ.copy()
    if hz.SYSTEM == 'linux' and hz.INSTALLED:
        env['LD_LIBRARY_PATH'] = str(hz.ROOT/'Runtime/lib')
    return env


def native_generator(configuration=None):
    # Only binaries in this explicitly selected SDK, in a fixed bounded order.
    for selected in ((configuration,) if configuration else ('Debug', 'Release')):
        path = hz.binaries(selected) / 'HazelProject' / ('HazelProject' + hz.EXECUTABLE_SUFFIX)
        if path.is_file(): return path
    raise RuntimeError('SDK native HazelProject generator is missing; run SDK setup/build. '
                       'No duplicate Python template fallback is provided.')


def native_contract(configuration='Debug'):
    probe = subprocess.run([str(native_generator(configuration)), '--contract'], cwd=hz.ROOT, env=native_environment(),
                           capture_output=True, text=True, encoding='utf-8', timeout=10)
    if probe.returncode or probe.stdout.strip() != 'HAZEL_AUTHORING_CONTRACT=1':
        raise RuntimeError('Incompatible native generator contract; rebuild matching SDK tools')
    core = hz.binaries(configuration) / 'Hazel-ScriptCore/Hazel-ScriptCore.dll'
    if not core.is_file():
        raise RuntimeError('Missing ' + configuration + ' ScriptCore/contract validator; '
                           'build matching SDK tools')
    probe = metadata_audit(configuration, '--core-contract', core)
    if probe.returncode or 'HAZEL_SCRIPTCORE_CONTRACT=1' not in probe.stdout:
        raise RuntimeError(probe.stderr.strip() or
                           'Incompatible ScriptCore API contract; rebuild matching SDK tools')


def create_project(name, technical, destination, build=False):
    destination = destination.resolve()
    command = [native_generator(), 'create', '--name', name, '--identifier', technical,
               '--destination', destination, '--templates', hz.ROOT / 'Hazel/Resources/Templates']
    result = subprocess.run(list(map(str, command)), cwd=hz.ROOT, env=native_environment(),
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
    stage('Checking script build tools')
    try:
        preflight('scripts', configuration)
    except (OSError, RuntimeError, subprocess.SubprocessError):
        print('[authoring-failure] tools', flush=True)
        raise


def preflight(operation, configuration='Debug'):
    if operation == 'export' and not hz.TARGET['export_supported']:
        raise RuntimeError('Export/package support is not yet implemented for '+hz.SYSTEM+'; script compilation is supported. Use --operation scripts.')
    native_contract(configuration)
    if operation=='export' and not hz.INSTALLED: hz.diagnose()
    print('READY: Python, matching native tools and the private .NET SDK are available.',flush=True)
