"""Native arm64 application bundles; source SDKs remain separate authoring inputs."""
import hashlib
import json
from pathlib import Path
import plistlib
import shutil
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


def package(app, project, destination, archive_name=None):
    from internal.packaging import (authoring_identity, copy_engine_resources, copy_project, copy_runtime,
                                    licenses, load_project, managed_provenance, validate_engine_fonts,
                                    validate_project, write_archive)
    names = ('Hazelnut','Nutella') if app == 'all' else (app,)
    if project is not None:
        descriptor,config,assets=load_project(project, 'Release')
        inventories = {name: validate_project(descriptor,config,assets,include_import_sources=name == 'Hazelnut')
                       for name in names}
    validate_engine_fonts(hz.ROOT/'Hazel/Resources')
    destination=destination.resolve();destination.mkdir(parents=True,exist_ok=True)
    commit=hz.output(['git','-C',hz.ROOT,'rev-parse','HEAD'])
    from macos.metal_shaders import produce
    shaders = hz.ROOT/'build/metal-shaders/Release'
    produced = produce('Release', shaders)
    artifacts = [shaders/(name+('.metallib' if name in ('ImGui','XeGTAO','TemporalAA','LocalLightCull','ExposureMeter') else '.hzmetal')) for name in produced]
    for name in names:
        tag=f'{archive_name or name}-macos-arm64-Release'
        with tempfile.TemporaryDirectory(prefix='.package-',dir=destination) as temporary:
            root=Path(temporary)/tag;root.mkdir()
            bundle=root/(name+'.app');contents=bundle/'Contents'
            binary=contents/'MacOS'/name;binary.parent.mkdir(parents=True)
            hz.copy_changed(hz.binaries('Release')/name/name,binary)
            resources=contents/'Resources'
            copy_engine_resources(resources,name)
            # Never ship untracked/stale developer artifacts copied from Resources.
            shutil.rmtree(resources/'shaders/metal', ignore_errors=True)
            for shader in artifacts:
                hz.copy_changed(shader,resources/'shaders/metal'/shader.name)
            (resources/'shaders/ImGui.metal').unlink()
            (resources/'shaders/TemporalAA.metal').unlink()
            (resources/'shaders/ExposureMeter.metal').unlink()
            (resources/'shaders/LocalLightCull.metal').unlink()
            (resources/'shaders/XeGTAO/XeGTAO.metal').unlink()

            if name=='Hazelnut':
                hz.copy_tree(hz.ROOT/'Hazelnut/Resources/Icons',resources/'Icons')
                hz.copy_changed(hz.ROOT/'Hazelnut/Resources/imgui.ini',resources/'imgui.ini')
            runtime = copy_runtime(resources)
            native_tools = []
            if name == 'Hazelnut':
                helper = contents/'MacOS/HazelProject'
                hz.copy_changed(hz.binaries('Release')/'HazelProject/HazelProject', helper)
                native_tools.append(helper)
            if project is not None:
                copy_project(descriptor,assets,resources/'Project',inventories[name])
            licenses(resources)
            if name == 'Hazelnut':
                hz.copy_changed(hz.ROOT/'Hazelnut/vendor/imgui-node-editor/LICENSE',
                                resources/'licenses/imgui-node-editor/LICENSE')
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
                      'metal_shaders': {p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(artifacts)},
                      'metal_shader_producer': {'fingerprint':(shaders/'producer.txt').read_text(),
                                                'imgui':json.loads((shaders/'ImGui.json').read_text()),
                                                'xegtao':json.loads((shaders/'XeGTAO.json').read_text()),
                                                'temporal_aa':json.loads((shaders/'TemporalAA.json').read_text())},
                      'source_dirty':bool(hz.output(['git','-C',hz.ROOT,'status','--porcelain'])),
                      'shader_tools':json.loads((hz.ROOT/'build/dependencies/install/Release-macos-arm64/shader-tools.json').read_text())}
            if name == 'Hazelnut':
                metadata['authoring_identity'] = authoring_identity()
            (resources/'build.json').write_text(json.dumps(metadata,indent=2)+'\n')
            (root/'LAUNCH.txt').write_text(f'{name}: macOS 27.0+, Apple Silicon, Automatic prefers Metal 4 when available. Override with --metal or --opengl (4.1).\n'
                f'Open {name}.app in Finder, or run its Contents/MacOS/{name} executable from any working directory.\n'
                'The private .NET runtime and prepared content are included.\n'
                + ('For Build Scripts or Export, place the matching HazelAuthoringTools directory beside Hazelnut.app.\n' if name=='Hazelnut' else '') +
                f'For Metal run {name}.app/Contents/MacOS/{name} --metal; offline shader libraries are included.\n'
                'Settings/cache/save data use writable platform user locations outside the bundle.\n'
                'Locally ad-hoc signed; no Developer ID, notarization or fresh-download Gatekeeper acceptance is claimed.\n',encoding='utf-8')
            # Every binary mutation and resource write precedes inside-out signing.
            for library in runtime_native: sign(library)
            for helper in native_tools:sign(helper)
            sign(binary);sign(bundle)
            hz.run(['codesign','--verify','--deep','--strict',bundle])
            target = write_archive(root, destination)
    return target
