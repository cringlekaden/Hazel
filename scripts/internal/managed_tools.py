"""Private .NET locations shared by script authoring and package validation."""
import json
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
from xml.sax.saxutils import quoteattr

import hazel as hz
from internal import dotnet as toolchain


PROJECT_FILE = 'HazelScripts.csproj'
CORAL_FILES = ('Coral.Managed.dll', 'Coral.Managed.deps.json', 'Coral.Managed.runtimeconfig.json')


def sdk_root():
    return toolchain.sdk_path(hz.ROOT)


def framework(root):
    return root/'shared/Microsoft.NETCore.App'/hz.PINS['dotnet']['runtime']


def runtime_scripts(configuration):
    if not hz.INSTALLED:
        return hz.binaries(configuration)/'Coral.Managed'
    if hz.SYSTEM == 'macos':
        return hz.ROOT/'Runtime/Nutella.app/Contents/Resources/Scripts'
    return hz.ROOT/'Runtime/Resources/Scripts'


def dotnet(cache):
    root = sdk_root()
    executable = toolchain.executable(root, hz.SYSTEM)
    version = hz.PINS['dotnet']['sdk']
    reference_pack = root/'packs/Microsoft.NETCore.App.Ref'/hz.PINS['dotnet']['runtime']/'ref/net10.0'
    required = (executable, root/'sdk'/version/'MSBuild.dll', root/'sdk'/version/'Roslyn/bincore/csc.dll',
                framework(root)/'System.Private.CoreLib.dll', reference_pack/'System.Runtime.dll')
    missing = [str(path.relative_to(root)) for path in required if not path.is_file()]
    if missing:
        raise RuntimeError(f'Matching .NET SDK {version} is incomplete at {root} (missing '+', '.join(missing)+'). '
                           + ('Reinstall the matching authoring tools.' if hz.INSTALLED else 'Run Hazel SDK setup.'))
    env = toolchain.environment(root, cache)
    for key in os.environ:
        if key.upper().startswith(('DOTNET_', 'COREHOST_', 'MSBUILD', 'NUGET_')) and key not in (
            'DOTNET_ROOT', 'DOTNET_CLI_HOME', 'DOTNET_NOLOGO', 'DOTNET_CLI_TELEMETRY_OPTOUT',
            'DOTNET_CLI_WORKLOAD_UPDATE_NOTIFY_DISABLE'):
            env.pop(key, None)
    home = cache/'dotnet-home'
    home.mkdir(parents=True, exist_ok=True)
    env.update(DOTNET_MULTILEVEL_LOOKUP='0', DOTNET_GENERATE_ASPNET_CERTIFICATE='false',
               MSBUILDDISABLENODEREUSE='1', NUGET_PACKAGES=str(cache/'nuget-packages'))
    return executable, env


def metadata_audit(configuration, *arguments):
    application = hz.binaries(configuration)/'PackageAudit/PackageAudit.dll'
    if not application.is_file():
        raise RuntimeError('Missing ' + configuration + ' PackageAudit. Build or reinstall matching SDK tools.')
    executable, env = dotnet(hz.AUTHORING_CACHE)
    runtime = hz.PINS['dotnet']['runtime']
    command = [executable, 'exec', '--fx-version', runtime, application, *arguments]
    return subprocess.run(list(map(str, command)), cwd=sdk_root(), env=env,
                          capture_output=True, text=True, encoding='utf-8', timeout=60)


def compile_project(scripts, core, name, configuration, staging, *, export_root=None):
    recipe = scripts/PROJECT_FILE
    if not recipe.is_file():
        # Existing projects with ordinary C# source can rebuild in the new SDK
        # without modifying an imported project's saved files or old recipe.
        source = scripts/'Source'
        if not any(source.rglob('*.cs')):
            raise RuntimeError('No C# source in ' + str(source) + '. Rebuild binary-only plugins for .NET 10.')
        source_pattern = quoteattr(source.as_posix().replace('%', '%25').replace(';', '%3B') + '/**/*.cs')
        recipe = staging/PROJECT_FILE
        recipe.write_text(f'''<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net10.0</TargetFramework>
    <EnableDefaultCompileItems>false</EnableDefaultCompileItems>
  </PropertyGroup>
  <ItemGroup>
    <Compile Include={source_pattern} />
    <Reference Include="Hazel-ScriptCore">
      <HintPath>$(HazelScriptCore)</HintPath>
      <Private>false</Private>
    </Reference>
  </ItemGroup>
</Project>
''', encoding='utf-8')
    config = staging/'NuGet.Config'
    config.write_text('<configuration><packageSources><clear /></packageSources></configuration>\n', encoding='utf-8')
    selection = {'sdk': {'version': hz.PINS['dotnet']['sdk'], 'rollForward': 'disable', 'allowPrerelease': False}}
    (staging/'global.json').write_text(json.dumps(selection), encoding='utf-8')
    executable, env = dotnet(hz.AUTHORING_CACHE)
    output = staging/'output'
    # Never record the reviewer's path or the random staging name in the game DLL.
    portable = [] if export_root is None else ['-p:DebugType=None', '-p:DebugSymbols=false',
                                                '-p:PathMap='+str(export_root)+'=Game']
    hz.run([executable, 'build', recipe, '--configuration', configuration, '--framework', 'net10.0',
            '--configfile', config, '--artifacts-path', staging/'artifacts', '--output', output,
            '--no-self-contained', '--disable-build-servers', '-p:NuGetAudit=false',
            '-p:RestoreSources=', '-p:RestoreAdditionalProjectSources=', '-p:RestoreFallbackFolders=',
            '-p:ImportDirectoryBuildProps=false', '-p:ImportDirectoryBuildTargets=false',
            '-p:AssemblyName='+name, '-p:HazelScriptAssemblyName='+name, '-p:HazelScriptCore='+str(core), *portable],
           cwd=staging, env=env)
    return output


def trusted_inputs(assets, module, staging):
    """Compile a private snapshot containing only Hazel's offline build inputs."""
    from internal.export_plan import members, script_references, validate_names
    scripts = assets/'Scripts'
    if scripts.is_symlink() or not scripts.is_dir():
        raise RuntimeError('Provide project-owned Scripts/Source or replace the binary-only game module.')
    snapshot = staging/'Scripts'
    snapshot.mkdir()
    inputs = members(scripts)
    def copy(relative):
        target = snapshot/relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(inputs[relative].read_bytes())
    if PROJECT_FILE in inputs:
        copy(PROJECT_FILE)
        for hint in script_references(snapshot/PROJECT_FILE):
            validate_names([hint])
            if (hint not in inputs or not hint.endswith('.dll') or
                    inputs[hint].parent != module.parent or inputs[hint] == module):
                raise RuntimeError('Provide a referenced DLL beside the game module: '+hint)
            copy(hint)
    for relative in sorted(inputs):
        if (relative.startswith('Source/') and relative.endswith('.cs') and
                not any(p.startswith('.') or p.casefold() in ('obj', 'bin', 'intermediates', 'bin-int')
                        for p in Path(relative).parts)):
            copy(relative)
    if not (snapshot/'Source').is_dir():
        raise RuntimeError('No C# source in '+str(scripts/'Source')+
                           '. For a binary-only project, replace the DLL and its dependencies with a matching .NET 10 build.')
    return snapshot


def audit_build(configuration, core, output, module, scripts):
    from internal.export_plan import script_references

    # MSBuild omits Private=false references. Audit the game beside the
    # declared snapshot DLLs, without adding those inputs to publish_output.
    recipe = scripts/PROJECT_FILE
    if recipe.is_file():
        references = [scripts/hint for hint in script_references(recipe)]
        if references:
            output = shutil.copytree(output, output.parent/'audit')
            for dependency in references:
                sibling = output/dependency.name
                if not sibling.exists():
                    shutil.copyfile(dependency, sibling)
                elif sibling.read_bytes() != dependency.read_bytes():
                    raise RuntimeError('Conflicting script dependency: '+dependency.name)
    inventory = output.parent/'assemblies.txt'
    inventory.write_text(''.join(str(path)+'\n' for path in sorted(output.glob('*.dll'))
                                 if path.name != core.name), encoding='utf-8')
    result = metadata_audit(configuration, core, output/module.name, inventory, framework(sdk_root()),
                            runtime_scripts(configuration)/'Coral.Managed.dll')
    if result.returncode:
        raise RuntimeError(result.stderr.strip() or 'Managed dependency audit failed')


def publish_output(output, module):
    if not (output/module.name).is_file():
        raise RuntimeError('Script build must produce ' + module.name)
    module.parent.mkdir(parents=True, exist_ok=True)
    # Publish dependencies and symbols before replacing the module watched by the editor.
    files = sorted(output.iterdir(), key=lambda path: path.name == module.name)
    for source in files:
        if source.name == 'Hazel-ScriptCore.dll' or source.suffix.lower() not in ('.dll', '.pdb') or not source.is_file():
            continue
        destination = module.parent/source.name
        data = source.read_bytes()
        if destination.is_file() and destination.read_bytes() == data:
            continue
        with tempfile.NamedTemporaryFile(prefix=destination.name+'.', dir=module.parent, delete=False) as handle:
            temporary = Path(handle.name)
        try:
            temporary.write_bytes(data)
            os.replace(temporary, destination)
        finally:
            temporary.unlink(missing_ok=True)
    for symbols in (module.with_suffix('.pdb'), module.with_name(module.name+'.mdb')):
        if symbols.is_file() and not (output/symbols.name).is_file():
            symbols.unlink()
