"""Native arm64 application bundles; source SDKs remain separate authoring inputs."""
import hashlib
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import tempfile

import hazel as hz


def copy_managed_profile(sdk, destination, *, compiler=False):
    """Keep the runtime and mcs profile, excluding unrelated SDK tools and third-party assemblies."""
    base = sdk/'lib/mono'
    for profile in (('4.5', '4.7.2-api') if compiler else ('4.5',)):
        for source in (base/profile).rglob('*'):
            relative = source.relative_to(base/profile)
            if len(relative.parts) > 1 and relative.parts[0] != 'Facades':
                continue
            if not source.is_file() or 'RabbitMQ' in source.name:
                continue
            assembly = source.name.endswith(('.dll', '.dll.config')) and source.name.startswith(
                    ('mscorlib.', 'System.', 'Mono.', 'Microsoft.CSharp.', 'I18N.', 'netstandard.',
                     'WindowsBase.', 'Accessibility.', 'SMDiagnostics.', 'CustomMarshalers.'))
            if not assembly and not (compiler and source.name == 'mcs.exe'):
                continue
            hz.copy_changed(source, destination/'lib/mono'/profile/relative)
            # Strong-name resolution in the relocated Mono CLI probes the GAC.
            if profile == '4.5' and source.is_symlink():
                target = source.resolve(strict=True)
                path = target.relative_to((base/'gac').resolve())
                hz.copy_changed(target, destination/'lib/mono/gac'/path)


def output(*args):
    return subprocess.check_output(list(map(str,args)),text=True).strip()


def dependencies(binary):
    return [line.strip().split(' (',1)[0] for line in output('otool','-L',binary).splitlines()[1:]]


def audit_binary(binary, native):
    if output('lipo','-archs',binary).split()!=['arm64']:
        raise RuntimeError('Package binary is not native arm64: '+str(binary))
    lines=output('otool','-l',binary).splitlines()
    minima=[line.split()[1] for line in lines if line.strip().startswith('minos ')]
    if not minima or any(tuple(map(int,version.split('.')))>(27,0) for version in minima):
        raise RuntimeError('Package binary exceeds macOS 27.0 floor: '+str(binary))
    for dependency in dependencies(binary):
        if dependency.startswith(('/System/Library/','/usr/lib/')):continue
        if dependency.startswith('@rpath/') and (native/Path(dependency).name).is_file():continue
        raise RuntimeError('Unresolved or producer-dependent Mach-O load: '+dependency+' in '+str(binary))
    # Rpaths are a second independent source of accidental producer dependencies.
    for index,line in enumerate(lines):
        if line.strip()=='cmd LC_RPATH':
            path=next(v.strip().split(' ',1)[1].split(' (offset',1)[0] for v in lines[index:index+5] if v.strip().startswith('path '))
            if not path.startswith(('@executable_path/','@loader_path/')):
                raise RuntimeError('Absolute/unowned package rpath: '+path)
    return {'architecture':'arm64','minimum_macos':minima,'dependencies':dependencies(binary)}


def sign(path):
    hz.run(['codesign','--force','--sign','-','--timestamp=none',path])


def relocate_executable(executable):
    # Build products use the loose development layout. Only the staged copy is
    # rewritten; generated Xcode settings remain useful for ordinary IDE runs.
    hz.run(['install_name_tool','-rpath','@executable_path/mono/lib',
            '@executable_path/../Frameworks',executable])


def package(app, project, destination, archive_name=None):
    from internal.packaging import (authoring_identity, copy_engine_resources, copy_project, licenses, load_project,
                                    validate_engine_fonts, validate_project, write_archive)
    names = ('Hazelnut','Nutella') if app == 'all' else (app,)
    if project is not None:
        descriptor,config,assets=load_project(project, 'Release')
        inventories = {name: validate_project(descriptor,config,assets,include_import_sources=name == 'Hazelnut')
                       for name in names}
    validate_engine_fonts(hz.ROOT/'Hazel/Resources')
    destination=destination.resolve();destination.mkdir(parents=True,exist_ok=True)
    sdk=hz.mono_prefix();commit=hz.output(['git','-C',hz.ROOT,'rev-parse','HEAD'])
    provenance=json.loads((sdk.parent/'candidate-manifest.json').read_text())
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
            resources=contents/'Resources';native=contents/'Frameworks';mono=resources/'Mono'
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
            hz.copy_changed(hz.binaries('Release')/'Hazel-ScriptCore/Hazel-ScriptCore.dll',resources/'Scripts/Hazel-ScriptCore.dll')
            copy_managed_profile(sdk, mono)
            hz.copy_tree(sdk/'etc/mono',mono/'etc/mono')
            # Profiles/config are resources; Frameworks contains native code
            # only. Mono's dynamic helper mappings use the same audited rpath
            # as the embedding executable rather than a producer lib directory.
            config_file=mono/'etc/mono/config'
            config_file.write_text(config_file.read_text().replace('$mono_libdir/','@rpath/'))
            for source in (sdk/'lib').glob('*.dylib'):
                hz.copy_changed(source.resolve(),native/source.name)
            native_tools=[]
            if name=='Hazelnut':
                helper=contents/'MacOS/HazelProject'
                hz.copy_changed(hz.binaries('Release')/'HazelProject/HazelProject',helper)
                relocate_executable(helper);native_tools.append(helper)
            relocate_executable(binary)
            if project is not None:
                copy_project(descriptor,assets,resources/'Project',inventories[name])
            licenses(resources)
            if name == 'Hazelnut':
                hz.copy_changed(hz.ROOT/'Hazelnut/vendor/imgui-node-editor/LICENSE',
                                resources/'licenses/imgui-node-editor/LICENSE')
            for notice in ('LICENSE','COPYING.LIB'):
                hz.copy_changed(sdk/notice,resources/'licenses/Mono-candidate'/notice)
            (resources/'licenses/Mono-candidate/provenance.json').write_text(json.dumps(provenance,indent=2)+'\n')
            with (contents/'Info.plist').open('wb') as stream:
                plistlib.dump({'CFBundleIdentifier':'com.kadencringle.hazel.'+name.lower(),
                    'CFBundleName':name,'CFBundleDisplayName':name,'CFBundleExecutable':name,
                    'CFBundlePackageType':'APPL','CFBundleShortVersionString':'0.1.0',
                    # A Git hash is not an Apple bundle version. These are local
                    # development snapshots; build.json carries exact identity.
                    'CFBundleVersion':'1', 'LSMinimumSystemVersion':'27.0',
                    'LSArchitecturePriority':['arm64'],'NSHighResolutionCapable':True,
                    'NSPrincipalClass':'NSApplication'},stream)
            closure={str(p.relative_to(contents)):audit_binary(p,native) for p in [binary,*native_tools,*sorted(native.glob('*.dylib'))]}
            metadata={'commit':commit,'configuration':'Release','platform':'macos','architecture':'arm64',
                      'minimum_macos':'27.0','project':descriptor.name if project is not None else None,'signing':'local ad-hoc',
                      'native_dependencies':closure,'mono_source':provenance['source'],
                      'mono_producer':provenance['producer'],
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
                'Mono runtime and prepared content are included.\n'
                + ('For Build Scripts or Export, place the matching HazelAuthoringTools directory beside Hazelnut.app.\n' if name=='Hazelnut' else '') +
                f'For Metal run {name}.app/Contents/MacOS/{name} --metal; offline shader libraries are included.\n'
                'Settings/cache/save data use writable platform user locations outside the bundle.\n'
                'Locally ad-hoc signed; no Developer ID, notarization or fresh-download Gatekeeper acceptance is claimed.\n',encoding='utf-8')
            # Every binary mutation and resource write precedes inside-out signing.
            for library in sorted(native.glob('*.dylib')):sign(library)
            for helper in native_tools:sign(helper)
            sign(binary);sign(bundle)
            hz.run(['codesign','--verify','--deep','--strict',bundle])
            target = write_archive(root, destination)
    return target
