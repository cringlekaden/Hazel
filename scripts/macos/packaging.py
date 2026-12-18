"""Native arm64 application bundles; source SDKs remain separate authoring inputs."""
import hashlib
import json
from pathlib import Path
import plistlib
import subprocess
import tempfile

import hazel as hz


def output(*args):
    return subprocess.check_output(list(map(str,args)),text=True).strip()


def dependencies(binary):
    return [line.strip().split(' (',1)[0] for line in output('otool','-L',binary).splitlines()[1:]]


def audit_binary(binary, executable_dir):
    if output('lipo','-archs',binary).split()!=['arm64']:
        raise RuntimeError('Package binary is not native arm64: '+str(binary))
    commands = output('otool','-l',binary).splitlines()
    minima = []
    rpaths = []
    identities = []
    for index, line in enumerate(commands):
        command = line.strip()
        if command == 'cmd LC_BUILD_VERSION':
            minima.append(commands[index+3].split()[1])
        elif command == 'cmd LC_VERSION_MIN_MACOSX':
            minima.append(commands[index+2].split()[1])
        elif command == 'cmd LC_RPATH':
            path = commands[index+2].strip().split(' ',1)[1].split(' (offset',1)[0]
            if path == '@loader_path' or path.startswith('@loader_path/'):
                rpaths.append(binary.parent/path.removeprefix('@loader_path').lstrip('/'))
            elif path == '@executable_path' or path.startswith('@executable_path/'):
                rpaths.append(executable_dir/path.removeprefix('@executable_path').lstrip('/'))
            else:
                raise RuntimeError('Absolute/unowned package rpath: '+path)
        elif command == 'cmd LC_ID_DYLIB':
            identities.append(commands[index+2].strip().split(' ',1)[1].split(' (offset',1)[0])
    if not minima or any(tuple(map(int, (version+'.0.0').split('.')[:3])) > (27, 0, 0) for version in minima):
        raise RuntimeError('Package binary exceeds macOS 27.0 floor: '+str(binary))
    loads = dependencies(binary)
    owned = (executable_dir.parent if executable_dir.name == 'MacOS' else executable_dir).resolve()
    for dependency in loads:
        if dependency.startswith(('/System/Library/', '/usr/lib/')) or dependency in identities:
            continue
        for prefix, roots in (('@rpath/', rpaths), ('@loader_path/', [binary.parent]),
                              ('@executable_path/', [executable_dir])):
            if not dependency.startswith(prefix):
                continue
            candidates = [(root/dependency.removeprefix(prefix)).resolve() for root in roots]
            if any(path.is_relative_to(owned) and path.is_file() for path in candidates):
                break
        else:
            raise RuntimeError('Unresolved or producer-dependent Mach-O load: '+dependency+' in '+str(binary))
    return {'architecture':'arm64','minimum_macos':minima,'dependencies':loads}


def runtime_binaries(runtime):
    return [runtime/'dotnet', *sorted(runtime.rglob('*.dylib'))]


def sign(path):
    hz.run(['codesign','--force','--sign','-','--timestamp=none',path])


def shader_generation():
    from macos.metal_shaders import generation
    return generation('Release', hz.ROOT/'build/metal-shaders/Release')


def check_stage(receipt, name):
    from internal.metal_delivery import verify
    receipt.recheck(name + ' producer')
    verify(hz.binaries('Release')/name/'Resources/shaders/metal', receipt.hashes, name + ' host stage')


def package(app, project, destination, archive_name=None, *, template=None, receipt=None, template_manifest=None, source_checks=None):
    from internal.export_archive import write_verified_archive
    from internal.mac_inventory import Inputs, record
    from internal.metal_delivery import checked_path, verify_packaged
    from internal.packaging import (authoring_identity, header_notices, load_project, managed_provenance, validate_engine_fonts,
                                    validate_project)
    names = ('Hazelnut','Nutella') if app == 'all' else (app,)
    if project is not None and 'Nutella' in names:
        from internal.packaging import package as planned_package
        return planned_package(app, project, destination, archive_name)
    inputs = Inputs()
    if app == 'Hazelnut':
        # The caller's --project belongs exclusively to the game planner.
        project = inputs.sample()
        descriptor, config, assets = load_project(project, 'Release')
        validate_project(descriptor, config, assets, exact_game=True)
        print('Editor sample: Starter2D (fixed editable inventory)', flush=True)
    elif app != 'Nutella':
        raise RuntimeError('A combined package requires an explicit game project')
    validate_engine_fonts(hz.ROOT/'Hazel/Resources')
    destination = checked_path(destination, 'Mac package output')
    destination.mkdir(parents=True, exist_ok=True)
    commit=hz.output(['git','-C',hz.ROOT,'rev-parse','HEAD'])
    shaders = hz.ROOT/'build/metal-shaders/Release'
    receipt = receipt or shader_generation()
    for name in names:
        check_stage(receipt, name)
    for name in names:
        tag=f'{archive_name or name}-macos-arm64-Release'
        with tempfile.TemporaryDirectory(prefix='.package-',dir=destination) as temporary:
            root=Path(temporary)/tag;root.mkdir()
            bundle=root/(name+'.app');contents=bundle/'Contents'
            binary=contents/'MacOS'/name;binary.parent.mkdir(parents=True)
            resources = contents/'Resources'
            inputs.resources(name == 'Hazelnut', receipt)
            inputs.copy(resources)
            header_notices(resources)
            inputs.generated(resources, 'licenses/vendor/filewatch/HEADER-NOTICE.txt',
                             'licenses/vendor/mikktspace/HEADER-NOTICE.txt')
            if project is not None:
                validate_project(*load_project(resources/'Project'/descriptor.name, 'Release'), exact_game=True)
            runtime = resources/'Scripts/dotnet'
            native_tools = [contents/'MacOS/HazelProject'] if name == 'Hazelnut' else []
            for path in [binary, *native_tools]:
                source = hz.binaries('Release')/path.name/path.name
                inputs.require(source)
                hz.copy_changed(source, path)
                hz.run(['strip', '-S', path])
            for source in (hz.ROOT/'scripts/dependencies/slang.json',
                           hz.ROOT/'build/dependencies/install/Release-macos-arm64/shader-tools.json'):
                inputs.require(source)
            version, build = (resources/'Version.txt').read_text().split()
            with (contents/'Info.plist').open('wb') as stream:
                plistlib.dump({'CFBundleIdentifier':'com.kadencringle.hazel.'+name.lower(),
                    'CFBundleName':name,'CFBundleDisplayName':name,'CFBundleExecutable':name,
                    'CFBundlePackageType':'APPL','CFBundleShortVersionString':version,
                    # A Git hash is not an Apple bundle version. These are local
                    # development snapshots; build.json carries exact identity.
                    'CFBundleVersion':build, 'LSMinimumSystemVersion':'27.0',
                    'LSArchitecturePriority':['arm64'],'NSHighResolutionCapable':True,
                    'NSPrincipalClass':'NSApplication'},stream)
            from internal.branding import apply_identity
            apply_identity(root, name, config if project is not None else None)
            runtime_native = runtime_binaries(runtime)
            closure = {str(p.relative_to(contents)):audit_binary(p, binary.parent if p not in runtime_native else runtime)
                       for p in [binary, *native_tools, *runtime_native]}
            metadata={'commit':commit,'configuration':'Release','platform':'macos','architecture':'arm64',
                      'minimum_macos':'27.0','project':descriptor.name if project is not None else None,'signing':'local ad-hoc',
                      'native_dependencies':closure, 'managed_runtime':managed_provenance(),
                      'metal_shaders': receipt.hashes,
                      'metal_shader_producer': {'slang':json.loads((hz.ROOT/'scripts/dependencies/slang.json').read_text()),
                                                'fingerprint':(shaders/'producer.txt').read_text(),
                                                'imgui':json.loads((shaders/'ImGui.json').read_text()),
                                                'xegtao':json.loads((shaders/'XeGTAO.json').read_text()),
                                                'temporal_aa':json.loads((shaders/'TemporalAA.json').read_text())},
                      'source_dirty':bool(hz.output(['git','--no-optional-locks','-C',hz.ROOT,'status','--porcelain', '--', '.', ':(exclude)*.hproj.build.json'])),
                      'shader_tools':json.loads((hz.ROOT/'build/dependencies/install/Release-macos-arm64/shader-tools.json').read_text())}
            if name == 'Hazelnut':
                metadata['authoring_identity'] = authoring_identity()
            for field in ('compiler', 'sdk'):
                if metadata['shader_tools'].get(field):
                    metadata['shader_tools'][field] = Path(metadata['shader_tools'][field]).name
            (resources/'build.json').write_text(json.dumps(metadata,indent=2)+'\n')
            (root/'LAUNCH.txt').write_text(f'{name}: macOS 27.0+, Apple Silicon, Metal 4 is required.\n'
                f'Open {name}.app in Finder, or run its Contents/MacOS/{name} executable from any working directory.\n'
                'The private .NET runtime and prepared content are included.\n'
                + ('For Build Scripts or Export, place the matching HazelAuthoringTools directory beside Hazelnut.app.\n' if name=='Hazelnut' else '') +
                f'For Metal run {name}.app/Contents/MacOS/{name} --metal; offline shader libraries are included.\n'
                'Settings/cache/save data use writable platform user locations outside the bundle.\n'
                'Locally ad-hoc signed; no Developer ID, notarization or fresh-download Gatekeeper acceptance is claimed.\n',encoding='utf-8')
            # Every binary mutation and resource write precedes inside-out signing.
            inputs.generated(resources, 'build.json', 'Application.icns')
            inputs.expected = {(resources/key).relative_to(root).as_posix(): value
                               for key, value in inputs.expected.items()}
            inputs.generated(root, 'LAUNCH.txt', (contents/'Info.plist').relative_to(root).as_posix())
            for library in runtime_native:
                key = library.relative_to(root).as_posix()
                if inputs.expected[key] != record(library):
                    raise RuntimeError('Runtime changed before sealing: '+key)
                sign(library)
                inputs.expected[key] = record(library)
            for helper in native_tools:sign(helper)
            sign(binary);sign(bundle)
            hz.run(['codesign','--verify','--deep','--strict',bundle])
            inputs.generated(root, *(path.relative_to(root).as_posix() for path in
                                     [binary, *native_tools, contents/'_CodeSignature/CodeResources']))
            shader_path = resources.relative_to(root)/'shaders'

            def check_package():
                inputs.check(root)
                check_stage(receipt, name)
                verify_packaged(root/shader_path, receipt.hashes, name + ' signed package')

            check_package()
            if template is not None:
                root.rename(template)
                return template
            target = write_verified_archive(
                root, destination, inputs.expected, platform='macos', signed_app=bundle.name,
                check_extracted=lambda tree: verify_packaged(tree/shader_path, receipt.hashes, name + ' extraction'),
                before_publish=check_package)
            if template_manifest is not None:
                template_manifest.update(inputs.expected)
                if source_checks is not None:
                    source_checks.append(inputs.recheck_sources)
                data = ''.join(entry['sha256']+'  '+key+'\n' for key, entry in sorted(inputs.expected.items())).encode()
                template_manifest['SHA256SUMS'] = dict(sha256=hashlib.sha256(data).hexdigest(), mode=0o644, size=len(data))
    return target
