"""Relocatable Release distributions and descriptor-based project validation."""
from contextlib import contextmanager
import hashlib
import json
import os
import platform
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

import hazel as hz
from internal.authoring import native_environment
from internal.dotnet import coral_path, file_hash, nethost_path, runtime_parts
from internal.managed_tools import CORAL_FILES, PROJECT_FILE, framework, metadata_audit, runtime_scripts, sdk_root


def load_project(path, configuration=None):
    import yaml
    descriptor = path.resolve(strict=True)
    if descriptor.suffix != '.hproj': raise RuntimeError('Select a .hproj descriptor')
    from internal.authoring import native_generator
    native=subprocess.run([str(native_generator(configuration)),'validate',str(descriptor)],cwd=hz.ROOT,env=native_environment(),capture_output=True,text=True,encoding='utf-8',timeout=15)
    if native.returncode:raise RuntimeError(native.stderr.strip() or 'Native project schema validation failed')
    try:
        text = descriptor.read_text(encoding='utf-8')
        data = yaml.safe_load(text)
    except yaml.YAMLError as error: raise RuntimeError('Cannot parse project ' + str(descriptor) + ': ' + str(error)) from error
    config = data.get('Project') if isinstance(data, dict) else None
    if not isinstance(config, dict) or any(not isinstance(config.get(k), str) or not config[k] for k in ('Name', 'StartScene', 'AssetDirectory', 'ScriptModulePath')):
        raise RuntimeError('Project requires Name, StartScene, AssetDirectory and ScriptModulePath')
    if 'Application' in config:
        # yaml-cpp treats these as strings, including display names like "On" or "2026".
        config['Application'] = yaml.load(text, Loader=yaml.BaseLoader)['Project']['Application']
    assets = resolve_owned(descriptor.parent, config['AssetDirectory'])
    if not assets.is_dir(): raise RuntimeError('Missing asset root: ' + str(assets))
    for key in ('StartScene', 'ScriptModulePath'):
        resolve_owned(assets, config[key], exists=key!='ScriptModulePath')
    if 'CameraTour' in config:
        if not isinstance(config['CameraTour'], str) or Path(config['CameraTour']).suffix != '.hcam':
            raise RuntimeError('CameraTour must be a project-owned .hcam track')
        resolve_owned(assets, config['CameraTour'])
    if Path(config['StartScene']).suffix != '.hazel': raise RuntimeError('StartScene must be a .hazel scene')
    if Path(config['ScriptModulePath']).suffix != '.dll': raise RuntimeError('ScriptModulePath must select a compiled managed DLL')
    return descriptor, config, assets


def resolve_owned(root, reference, exists=True):
    reference = reference.replace('\\', '/')
    path = Path(reference)
    if path.anchor or re.match(r'^[A-Za-z]:', reference):
        raise RuntimeError('External asset reference is not portable: ' + reference + '. Move it inside the project and save its relative reference.')
    resolved = (root / path).resolve(strict=exists)
    if not resolved.is_relative_to(root.resolve()):
        raise RuntimeError('Asset reference/symlink escapes its project root: ' + reference)
    return resolved


def validate_project(descriptor, config, assets, include_import_sources=True):
    files, required_scripts = project_inventory(assets, include_import_sources, descriptor)
    included = {file.resolve() for file in files}
    module = resolve_owned(assets, config['ScriptModulePath'], exists=False)
    module_present = module.is_file()
    if required_scripts and not module_present:
        raise RuntimeError('Assigned scripts require a compiled module at '+str(module)+': '+', '.join(sorted(required_scripts)))
    references = ['StartScene']
    if module_present: references.append('ScriptModulePath')
    if 'CameraTour' in config: references.append('CameraTour')
    for key in references:
        if resolve_owned(assets,config[key]) not in included:
            raise RuntimeError(key+' selects excluded compiler output. Move/stage this dependency into project assets before packaging.')
    scenes = [file for file in files if file.suffix in ('.hazel','.hprefab')]
    if not scenes: raise RuntimeError('No .hazel scenes in selected asset root')
    for file in assets.rglob('*'):
        if file.is_symlink() and not file.resolve().is_relative_to(assets): raise RuntimeError('External asset symlink: ' + str(file))
    # Native audit already loads every scene/prefab through its canonical schema,
    # hierarchy and authored-reference ownership checks. Its dependency output
    # above is checked against this package's exact inclusion/exclusion inventory.
    core = hz.binaries('Release') / 'Hazel-ScriptCore/Hazel-ScriptCore.dll'
    assembly_files = [file for file in files if file.suffix.lower()=='.dll']
    scripts = runtime_scripts('Release')
    runtime = scripts/'dotnet' if hz.INSTALLED else sdk_root()
    # Use the exact assembly inventory and framework selected for the package.
    with tempfile.TemporaryDirectory(prefix='hazel-assembly-audit-') as temporary:
        inventory = Path(temporary)/'assemblies.txt'
        if any('\n' in str(file) or '\r' in str(file) for file in assembly_files):
            raise RuntimeError('Portable assembly paths cannot contain line breaks')
        inventory.write_text(''.join(str(file)+'\n' for file in assembly_files), encoding='utf-8')
        result = metadata_audit('Release', core, module if module_present else '-', inventory,
                                framework(runtime), scripts/'Coral.Managed.dll')
    if result.returncode: raise RuntimeError(result.stderr.strip() or 'Managed dependency audit failed')
    known = {line.removeprefix('SCRIPT ') for line in result.stdout.splitlines() if line.startswith('SCRIPT ')}
    for name in sorted(required_scripts):
        if name not in known:raise RuntimeError('Unavailable compiled script class '+name+' in configured project module')
    print(result.stdout, end='')
    return files


def validate_sprites(assets, files, descriptor=None):
    _, scripts = audit_inventory(assets, files, descriptor)
    return scripts


def audit_inventory(assets, files, descriptor=None, dependency_only=()):
    # Metadata is parsed and decoded by the same native services as authoring/runtime.
    auditor = hz.binaries('Release') / 'SpriteAssetAudit' / ('SpriteAssetAudit.exe' if hz.SYSTEM=='windows' else 'SpriteAssetAudit')
    if not auditor.is_file():
        raise RuntimeError('Missing native SpriteAssetAudit; build the Release SDK before exporting')
    included = {file.resolve() for file in files}
    relative = [file.relative_to(assets).as_posix() for file in files]
    if any('\n' in name or '\r' in name for name in relative):
        raise RuntimeError('Portable asset paths cannot contain line breaks')
    with tempfile.TemporaryDirectory(prefix='hazel-sprite-audit-') as temporary:
        inventory = Path(temporary) / 'assets.txt'
        inventory.write_text(''.join(name+'\n' for name in relative), encoding='utf-8')
        env = native_environment()
        env['HAZEL_RESOURCES'] = str(runtime_scripts('Release').parent if hz.INSTALLED else hz.ROOT/'Hazel/Resources')
        command=[str(auditor),str(assets),str(inventory)]
        if descriptor is not None: command += ['--project',str(descriptor)]
        result = subprocess.run(command,capture_output=True,text=True,encoding='utf-8',env=env)
    if result.returncode:
        raise RuntimeError(result.stderr.strip() or 'Native sprite dependency audit failed')
    additional = set()
    for line in result.stdout.splitlines():
        if not line.startswith('DEPENDENCY '):
            continue
        reference = line[len('DEPENDENCY '):]
        resolved = resolve_owned(assets, reference)
        if resolved not in included:
            asset = assets/Path(reference)
            if asset not in dependency_only:
                raise RuntimeError('Asset dependency selects excluded compiler output: '+reference)
            additional.add(asset)
    print(result.stdout,end='')
    scripts = {line[len('SCRIPT_REQUIRED '):] for line in result.stdout.splitlines() if line.startswith('SCRIPT_REQUIRED ')}
    return sorted(set(files) | additional), scripts


def validate_engine_fonts(resources):
    auditor = hz.binaries('Release') / 'SpriteAssetAudit' / ('SpriteAssetAudit.exe' if hz.SYSTEM=='windows' else 'SpriteAssetAudit')
    env = native_environment()
    result=subprocess.run([str(auditor),'--engine-fonts',str(resources)],capture_output=True,text=True,encoding='utf-8',env=env)
    if result.returncode:raise RuntimeError(result.stderr.strip() or 'Engine font-family closure failed')
    print(result.stdout,end='')


# The dynamic loader, libc and the graphics-driver dispatch remain OS supplied.
# Everything else in the linked dependency closure is copied and accounted for.
LINUX_SYSTEM = {'libc.so.6', 'libm.so.6', 'libdl.so.2', 'libpthread.so.0', 'librt.so.1',
                'ld-linux-x86-64.so.2', 'libresolv.so.2', 'libutil.so.1', 'libanl.so.1', 'libGL.so.1', 'libGLX.so.0', 'libGLdispatch.so.0'}
WINDOWS_SYSTEM = {name.lower() + '.dll' for name in ('KERNEL32', 'USER32', 'GDI32', 'ADVAPI32', 'WINMM', 'WS2_32', 'BCRYPT', 'CRYPT32', 'OLE32', 'OLEAUT32', 'SHELL32', 'PSAPI', 'VERSION', 'COMBASE', 'SHLWAPI', 'COMDLG32', 'RPCRT4', 'UCRTBASE', 'NTDLL', 'SECUR32', 'IMM32', 'SETUPAPI', 'MSWSOCK', 'IPHLPAPI', 'WINHTTP', 'NORMALIZ', 'OPENGL32', 'DWMAPI', 'USERENV', 'MSCOREE', 'SSPICLI')}


def linux_dependencies(binary):
    env = os.environ.copy()
    env.pop('LD_LIBRARY_PATH', None)
    env.pop('LD_PRELOAD', None)
    text = subprocess.check_output(['ldd', str(binary)], text=True, env=env)
    missing = [line for line in text.splitlines() if 'not found' in line]
    if binary.name == 'libcoreclrtraceptprovider.so':
        missing = [line for line in missing if line.strip() != 'liblttng-ust.so.0 => not found']
    if missing:
        raise RuntimeError('Unresolved native dependencies in ' + str(binary) + ':\n' + '\n'.join(missing))
    result = {}
    for line in text.splitlines():
        match = re.match(r'\s*(\S+) => (/.+?) \(', line)
        if match: result[Path(match[1]).name] = Path(match[2])
    return result


def linux_license(source, destination):
    # Package-manager metadata provides attribution for the actual copied libraries,
    # rather than a guessed list of dependencies.
    if shutil.which('dpkg-query'):
        candidates = [str(source), str(source.resolve())]
        package = None
        for path in candidates:
            result = subprocess.run(['dpkg-query', '-S', path], text=True, capture_output=True)
            if result.returncode == 0:
                package = result.stdout.split(': ')[0].split(':')[0]; break
        if not package: raise RuntimeError('Cannot identify redistribution license for ' + str(source))
        notice = Path('/usr/share/doc') / package / 'copyright'
        if not notice.is_file(): raise RuntimeError('Missing copyright notice for ' + package)
        hz.copy_changed(notice, destination / (package + '.copyright'))
    elif shutil.which('pacman'):
        package = hz.output(['pacman', '-Qqo', source.resolve()])
        notices = Path('/usr/share/licenses') / package
        info = hz.output(['pacman', '-Qi', package])
        target = destination / package
        target.mkdir(parents=True, exist_ok=True)
        (target/'package.txt').write_text(info+'\n', encoding='utf-8')
        copied = notices.is_dir()
        if copied: hz.copy_tree(notices, target)
        license_line = next((line for line in info.splitlines() if line.startswith('Licenses')), '')
        names = license_line.split(':', 1)[-1].split()
        # Current Arch uses SPDX text files; older installations used common/
        # directories. Preserve package-specific notices as well when available.
        legacy = {'GPL':'GPL-2.0-or-later', 'LGPL':'LGPL-2.1-or-later'}
        for name in names:
            name = name.strip('()')
            if name in ('AND','OR','WITH'): continue
            spdx = Path('/usr/share/licenses/spdx') / (legacy.get(name,name)+'.txt')
            common = Path('/usr/share/licenses/common') / name
            if spdx.is_file(): hz.copy_changed(spdx,target/spdx.name); copied = True
            elif common.is_dir(): hz.copy_tree(common,target/name); copied = True
        if not copied: raise RuntimeError('Cannot identify license text for bundled ' + package + ' (' + license_line + ')')
    else: raise RuntimeError('Native redistribution license audit requires dpkg-query or pacman')


def copy_runtime(resources):
    scripts = resources/'Scripts'
    source = runtime_scripts('Release')
    for name in CORAL_FILES:
        hz.copy_changed(source/name, scripts/name)
    hz.copy_changed(hz.binaries('Release')/'Hazel-ScriptCore/Hazel-ScriptCore.dll', scripts/'Hazel-ScriptCore.dll')
    sdk = sdk_root()
    for part in runtime_parts(sdk, hz.SYSTEM, hz.PINS['dotnet']):
        target = scripts/'dotnet'/part.relative_to(sdk)
        if part.is_dir():
            hz.copy_tree(part, target)
        else:
            hz.copy_changed(part, target)
    return scripts/'dotnet'


def managed_provenance():
    pin = hz.PINS['dotnet']
    return {'coral_commit': hz.PINS['coral']['commit'], 'dotnet_runtime': pin['runtime'],
            'dotnet_sdk': pin['sdk'], **pin['artifacts'][hz.SYSTEM]}


def native_closure(executables, package, runtime):
    if not hz.TARGET['export_supported']:
        raise RuntimeError('Native packaging is not yet implemented for '+hz.SYSTEM)
    records = {}
    if hz.SYSTEM == 'linux':
        roots = [*executables, runtime/'dotnet', *runtime.rglob('*.so')]
        sources = {}
        # Resolve every consumer before writing $ORIGIN/lib. Otherwise ldd on
        # HazelProject can pick up Hazelnut's just-copied X11 libraries.
        dependencies = [(root, linux_dependencies(root)) for root in roots]
        for root, libraries in dependencies:
            for soname, source in libraries.items():
                resolved = source.resolve()
                if soname in sources:
                    if sources[soname] != resolved:
                        raise RuntimeError(f"Conflicting native dependency {soname}: {sources[soname]} and {resolved}")
                    continue
                sources[soname] = resolved
                if soname in LINUX_SYSTEM:
                    records[soname] = {'provided_by': 'operating system / graphics driver'}; continue
                if soname == 'liblttng-ust.so.0' and root.name == 'libcoreclrtraceptprovider.so':
                    continue
                if resolved.is_relative_to(runtime):
                    records[soname] = {'provided_by': 'private .NET runtime', 'sha256': file_hash(resolved, 'sha256')}
                    continue
                destination = package/'lib'/soname
                hz.copy_changed(resolved, destination)
                records[soname] = {'provided_by': 'package', 'sha256': file_hash(destination, 'sha256')}
                linux_license(source, package/'licenses/native')
        # Framework shims open these platform services by name at runtime.
        records.update({name: {'provided_by': 'operating system'} for name in ('ICU', 'OpenSSL', 'tzdata')})
        records['liblttng-ust.so.0'] = {'provided_by': 'operating system when optional CoreCLR LTTng tracing is enabled'}
    else:
        install, _ = hz.vs_toolchain()
        redists = sorted(install.glob('VC/Redist/MSVC/*/x64/Microsoft.VC143.CRT'))
        if not redists: raise RuntimeError('Install the Visual C++ 2022 x64 redistributable files component')
        for source in redists[-1].glob('*.dll'): hz.copy_changed(source, package/source.name)
        host = nethost_path(sdk_root(), hz.SYSTEM, hz.PINS['dotnet'])/'nethost.dll'
        hz.copy_changed(host, package/host.name)
        inspectors = sorted(install.glob('VC/Tools/MSVC/*/bin/Hostx64/x64/dumpbin.exe'))
        if not inspectors: raise RuntimeError('dumpbin.exe is required for native dependency audit')
        # Managed assemblies in the framework also use PE containers. Inspect
        # imports of the muxer and framework shims without resolving any DLLs.
        roots = [*executables, *package.glob('*.dll'), runtime/'dotnet.exe', *runtime.rglob('*.dll')]
        bundled = {path.name.lower() for path in roots}
        for root in roots:
            output = hz.output([inspectors[-1], '/DEPENDENTS', root])
            for name in re.findall(r'^\s+(\S+\.dll)\s*$', output, re.M | re.I):
                low = name.lower()
                if low.endswith('d.dll') and low.startswith(('msvcp', 'vcruntime', 'ucrt')):
                    raise RuntimeError('Debug CRT cannot be distributed: ' + name)
                if low in WINDOWS_SYSTEM or low.startswith(('api-ms-win-', 'ext-ms-win-')):
                    records[name] = {'provided_by': 'Windows 10 or newer'}
                elif low in bundled: records[name] = {'provided_by': 'package'}
                else: raise RuntimeError('Unresolved/non-OS native DLL: ' + name + ' imported by ' + str(root))
        (package/'licenses/VC-runtime.txt').write_text('Application-local Release Microsoft.VC143.CRT from the installed Visual Studio redistribution directory.\nhttps://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files\n', encoding='utf-8')
    return records


def licenses(package):
    for name, file in (('harfbuzz','COPYING'),('libunibreak','LICENCE'),('SheenBidi','LICENSE')):
        if not (hz.ROOT/'Hazel/vendor'/name/file).is_file():
            raise RuntimeError('Missing linked typography dependency notice: '+name+'/'+file)
    if not (hz.ROOT/'scripts/dependencies/licenses/typography/LICENSE-Unicode.txt').is_file():
        raise RuntimeError('Missing Unicode data notice for linked typography dependencies')
    hz.copy_changed(hz.ROOT/'LICENSE', package/'licenses/Hazel/LICENSE')
    hz.copy_changed(hz.ROOT/'Hazel/Resources/shaders/XeGTAO/LICENSE', package/'licenses/XeGTAO/LICENSE')
    hz.copy_changed(coral_path(hz.ROOT)/'LICENSE', package/'licenses/Coral/LICENSE')
    for notice in ('LICENSE.txt', 'ThirdPartyNotices.txt'):
        hz.copy_changed(sdk_root()/notice, package/'licenses/dotnet'/notice)
    # These vendored headers carry their notices inline.
    for name, header in (('filewatch', 'FileWatch.h'), ('mikktspace', 'mikktspace.h'),
                         ('Glad', 'include/KHR/khrplatform.h')):
        text = (hz.ROOT/'Hazel/vendor'/name/header).read_text()
        if name == 'filewatch':
            notice = text.split('#', 1)[0]
        else:
            notice = text[:text.index('*/', text.index('Copyright')) + 2]
        output = package/'licenses/vendor'/name/'HEADER-NOTICE.txt'
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_text(notice.strip()+'\n')
    for source in (hz.ROOT/'Hazel/vendor').iterdir():
        if source.is_dir():
            for notice in source.rglob('*'):
                if notice.is_file() and notice.name.lower().startswith(('license', 'licence', 'copying', 'copyright', 'notice', 'patents')):
                    hz.copy_changed(notice, package/'licenses/vendor'/source.name/notice.relative_to(source))
    for config in ('Release',):
        path = hz.ROOT/'build/dependencies/install'/f'{config}-{hz.SYSTEM}-{hz.ARCHITECTURE}/licenses'
        hz.copy_tree(path, package/'licenses/shader-tools')
    hz.copy_changed(hz.ROOT/'Hazel/Resources/fonts/opensans/LICENSE.txt', package/'licenses/OpenSans/LICENSE.txt')
    hz.copy_tree(hz.ROOT/'scripts/dependencies/licenses/typography',package/'licenses/typography')


def authored_files(assets, *, include_script_recipe=False):
    if (assets/'.hazel-relocation').exists():
        raise RuntimeError('Open the project in Hazelnut to finish asset relocation before export')
    for source in sorted(assets.rglob('*')):
        if not source.is_file(): continue
        relative = source.relative_to(assets)
        if source.name.endswith('.henv.prepare.lock'): continue
        if relative.parts[0] in ('.hazel-relocation.lock', '.hazel-relocation', '.hazel-relocation-retired'):
            continue
        if any(part in ('Intermediates', 'bin', 'bin-int', 'obj') for part in relative.parts): continue
        if include_script_recipe and relative == Path('Scripts')/PROJECT_FILE:
            yield source
            continue
        if relative == Path('Scripts/premake5.lua'): continue
        if source.suffix in ('.pdb', '.mdb', '.sln', '.csproj', '.make', '.user') or source.name == 'Makefile': continue
        yield source


def project_inventory(assets, include_import_sources, descriptor=None, *, build_scripts=False):
    files = list(authored_files(assets, include_script_recipe=include_import_sources or build_scripts))
    if include_import_sources:
        return audit_inventory(assets, files, descriptor)

    import yaml
    reserved = set()
    original_sidecars = set()
    # The importer owns the initial snapshot and every generation directory.
    # The native audit resolves the exact accepted geometry and any independently
    # bound image inside those directories from the authored runtime documents.
    manifests = sorted((path for path in files if path.name == 'Import.himport'), key=lambda path: len(path.parts))
    for manifest in manifests:
        if any(parent in reserved for parent in manifest.parents):
            continue
        if manifest.stat().st_size > 4 * 1024 * 1024:
            raise RuntimeError('Import manifest exceeds size limit: '+str(manifest))
        document = yaml.safe_load(manifest.read_text(encoding='utf-8'))
        entry = document.get('Import') if isinstance(document, dict) else None
        if not isinstance(entry, dict):
            raise RuntimeError('Missing Import mapping: '+str(manifest))
        base = manifest.parent
        reserved.update((base/'source', base/'generations'))
        if entry.get('ProjectSource'):
            original = resolve_owned(assets,entry['ProjectSource'],exists=False)
            original = assets / original.relative_to(assets.resolve())
            bundles = [base/'source', *(base/'generations').glob('*/source')]
            for bundle in bundles:
                for sidecar in bundle.rglob('*'):
                    if sidecar.is_file():
                        original_sidecars.add(original.parent / sidecar.relative_to(bundle))

    roots = []
    dependency_only = set()
    for file in files:
        if file.suffix.lower() in ('.glb', '.gltf', '.fbx'):
            continue
        if not build_scripts and file.suffix.lower() == '.cs':
            continue
        if file in original_sidecars or any(parent in reserved for parent in file.parents):
            dependency_only.add(file)
        else:
            roots.append(file)
    return audit_inventory(assets, roots, descriptor, dependency_only)


def project_files(assets, include_import_sources=True):
    if include_import_sources:
        return authored_files(assets)
    return iter(project_inventory(assets, False)[0])


def copy_engine_resources(destination, app):
    for item in (hz.ROOT/'Hazel/Resources').iterdir():
        if app == 'Nutella' and item.name == 'Templates':
            continue
        if item.is_dir():
            hz.copy_tree(item,destination/item.name)
        elif item.is_file():
            hz.copy_changed(item,destination/item.name)


def copy_project(descriptor, assets, destination, files):
    hz.copy_changed(descriptor, destination/descriptor.name)
    for notice in descriptor.parent.iterdir():
        if notice.is_file() and (notice.name.lower().startswith(('license', 'copying', 'copyright', 'notice')) or notice.name=='README.md'):
            hz.copy_changed(notice, destination/notice.name)
    relative_root = assets.relative_to(descriptor.parent)
    for source in files:
        relative = source.relative_to(assets)
        hz.copy_changed(source, destination/relative_root/relative)
    relocated = destination/relative_root
    validate_sprites(relocated, list(project_files(relocated)), destination/descriptor.name)


@contextmanager
def prepared_export_project(project, destination, include_import_sources=False):
    from internal.authoring import stage, tools_ready, validate_build_tools
    stage('Checking saved project')
    descriptor, _, assets = load_project(project, 'Release')
    if destination.resolve().is_relative_to(assets):
        raise RuntimeError('Export destination must be outside the project Assets folder')
    for entry in assets.rglob('*'):
        if entry.is_symlink() and not entry.resolve().is_relative_to(assets):
            raise RuntimeError('External asset symlink: ' + str(entry))
    destination.mkdir(parents=True, exist_ok=True)
    files, required = project_inventory(assets, include_import_sources, descriptor, build_scripts=True)
    if not required:
        tools_ready()
        yield descriptor
        return
    validate_build_tools('Release')
    tools_ready()
    stage('Preparing a copy of the saved project')
    with tempfile.TemporaryDirectory(prefix='.export-project-', dir=destination) as temporary:
        snapshot = Path(temporary)/'Project'
        copy_project(descriptor, assets, snapshot, files)
        staged = snapshot/descriptor.name
        stage('Building release scripts for the package')
        hz.script_build(staged, 'Release', intermediate=Path(temporary)/'Build')
        yield staged


def authoring_identity():
    editor = hz.binaries('Release') / 'Hazelnut' / ('Hazelnut' + hz.EXECUTABLE_SUFFIX)
    return hashlib.sha256(editor.read_bytes()).hexdigest()


def write_archive(root, destination):
    files = sorted(path for path in root.rglob('*') if path.is_file() and path != root/'SHA256SUMS')
    (root/'SHA256SUMS').write_text(''.join(
        file_hash(path, 'sha256') + '  ' + path.relative_to(root).as_posix() + '\n'
        for path in files), encoding='utf-8')
    extension = 'gztar' if hz.SYSTEM == 'linux' else 'zip'
    archive = Path(shutil.make_archive(str(root), extension, root.parent, root.name))
    target = destination/archive.name
    os.replace(archive, target)
    target.with_name(target.name+'.sha256').write_text(
        file_hash(target, 'sha256')+'  '+target.name+'\n', encoding='utf-8')
    print('Packaged', target, flush=True)
    return target


def package(app, project, output, archive_name=None):
    if not hz.TARGET['export_supported']:
        raise RuntimeError('Export/package support is not yet implemented for '+hz.SYSTEM)
    if archive_name and (app=='all' or not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_-]*',archive_name)):
        raise RuntimeError('--name requires one application and a portable archive name')
    from internal.branding import apply_identity, check_art
    check_art(hz.ROOT)
    if hz.SYSTEM=='macos':
        from macos.packaging import package as macos_package
        return macos_package(app,project,output,archive_name)
    names = ('Hazelnut', 'Nutella') if app == 'all' else (app,)
    if project is not None:
        descriptor, config, assets = load_project(project, 'Release')
        inventories = {name: validate_project(descriptor, config, assets, include_import_sources=name == 'Hazelnut')
                       for name in names}
    validate_engine_fonts(hz.ROOT/'Hazel/Resources')
    output = output.resolve(); output.mkdir(parents=True, exist_ok=True)
    commit = hz.output(['git', '-C', hz.ROOT, 'rev-parse', 'HEAD'])
    for name in names:
        tag = f'{archive_name or name}-{hz.SYSTEM}-{hz.ARCHITECTURE}-Release'
        with tempfile.TemporaryDirectory(prefix='.package-', dir=output) as temporary:
            path = Path(temporary)/tag; path.mkdir()
            suffix = '.exe' if hz.SYSTEM == 'windows' else ''
            executable = hz.binaries('Release')/name/(name+suffix)
            if not executable.is_file(): raise RuntimeError('Build Release before packaging ' + name)
            hz.copy_changed(executable, path/executable.name)
            copy_engine_resources(path/'Resources', name)
            validate_engine_fonts(path/'Resources')
            if name == 'Hazelnut':
                hz.copy_tree(hz.ROOT/'Hazelnut/Resources/Icons', path/'Resources/Icons')
                hz.copy_changed(hz.ROOT/'Hazelnut/Resources/imgui.ini', path/'Resources/imgui.ini')
            runtime = copy_runtime(path/'Resources')
            if project is not None:
                copy_project(descriptor, assets, path if name == 'Nutella' else path/'Example', inventories[name])
            licenses(path)
            if name == 'Hazelnut':
                hz.copy_changed(hz.ROOT/'Hazelnut/vendor/imgui-node-editor/LICENSE',
                                path/'licenses/imgui-node-editor/LICENSE')
            executables = [path/executable.name]
            if name == 'Hazelnut':
                helper=hz.binaries('Release')/'HazelProject'/('HazelProject'+hz.EXECUTABLE_SUFFIX)
                if not helper.is_file():raise RuntimeError('Build/stage matching HazelProject for native import authoring')
                hz.copy_changed(helper,path/helper.name)
                executables.append(path/helper.name)
            apply_identity(path, name, config if project is not None else None)
            closure = native_closure(executables, path, runtime)
            metadata = {'commit': commit, 'configuration': 'Release', 'platform': hz.SYSTEM, 'architecture': hz.ARCHITECTURE, 'project': descriptor.name if project is not None else None, 'native_dependencies': closure, 'managed_runtime': managed_provenance(), 'source_dirty': bool(hz.output(['git', '-C', hz.ROOT, 'status', '--porcelain'])), 'libc': list(platform.libc_ver()) if hz.SYSTEM=='linux' else None, 'shader_tools': json.loads((hz.ROOT/'build/dependencies/install'/f'Release-{hz.SYSTEM}-{hz.ARCHITECTURE}/shader-tools.json').read_text())}
            if name == 'Hazelnut':
                metadata['authoring_identity'] = authoring_identity()
            (path/'build.json').write_text(json.dumps(metadata, indent=2)+'\n')
            (path/'LAUNCH.txt').write_text(f'{name} Release {hz.ARCHITECTURE}\n'+
                ('Run Nutella (Nutella.exe on Windows) from any working directory. It discovers the root .hproj. --help and --list-projects need no graphics/.NET initialization.\n' if name=='Nutella' else 'Run Hazelnut (Hazelnut.exe on Windows). The bundled Example opens automatically; File > Open Project selects other projects.\n')+
                'OpenGL 4.1 core or newer hardware/driver is required. No bundled software driver.\nWindows: Windows 10 x64 or newer; Release CRT is app-local.\nLinux: compatibility is determined by the build host; official CI archives target Ubuntu 24.04 (glibc 2.39) and newer, X11/GLX display and system OpenGL driver. Local Arch builds require the local glibc baseline.\nThe private .NET runtime is included. Linux uses operating-system ICU, OpenSSL and time zone data.\n'+
                ('For Build Scripts or Export, place the matching HazelAuthoringTools directory beside Hazelnut.\n' if name=='Hazelnut' else '')+
                'Writable cache/settings: platform user-data/Hazel/'+name+'. HAZEL_DATA can select a writable directory.\n', encoding='utf-8')
            target = write_archive(path, output)
    return target
