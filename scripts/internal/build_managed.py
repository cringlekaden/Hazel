"""Build checkout-owned managed targets from their SDK projects."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import hazel
from internal import dotnet


def build(configuration, target):
    sdk = dotnet.sdk_path(hazel.ROOT)
    projects = {
        'Coral.Managed': dotnet.coral_path(hazel.ROOT) / 'Coral.Managed/Coral.Managed-Static.csproj',
        'Hazel-ScriptCore': hazel.ROOT / 'Hazel-ScriptCore/Hazel-ScriptCore.csproj',
        'MigrationManagedFixture': hazel.ROOT / 'tests/migration/MigrationManagedFixture.csproj',
        'ExampleGameTests': hazel.ROOT / 'tests/examples/ExampleGameTests.csproj',
        'PackageAudit': hazel.ROOT / 'scripts/internal/managed/PackageAudit.csproj',
    }
    output = hazel.binaries(configuration) / target
    artifacts = hazel.ROOT / 'bin-int' / output.parent.name / target
    references = []
    if configuration == 'Release' and hazel.SYSTEM == 'macos' and target in ('Hazel-ScriptCore', 'Coral.Managed', 'PackageAudit'):
        # CodeView records otherwise retain the producer's absolute PDB path.
        references.extend(['-p:PathMap='+str(hazel.ROOT)+'=Hazel', '-p:DebugType=portable', '-p:Deterministic=true'])
    if target == 'MigrationManagedFixture':
        references.append('-p:HazelScriptCore=' + str(output.parent / 'Hazel-ScriptCore/Hazel-ScriptCore.dll'))
    env = dotnet.environment(sdk, hazel.ROOT / 'build')
    # Xcode exports TARGETNAME and neighboring variables that MSBuild imports
    # as case-insensitive properties of every managed project.
    producer_prefixes = ('TARGET', 'PROJECT', 'PRODUCT', 'MSBUILD', 'NUGET_')
    for key in list(env):
        if key.upper().startswith(producer_prefixes):
            env.pop(key)
    hazel.run([dotnet.executable(sdk, hazel.SYSTEM), 'build', projects[target],
               '--configuration', configuration, '--output', output,
               '--artifacts-path', artifacts, '--nologo',
               '-p:NuGetAudit=false', '-p:RestoreSources=', *references],
              cwd=sdk, env=env)


if __name__ == '__main__':
    build(*sys.argv[1:])
