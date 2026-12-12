"""Versioned editor tooling built from the existing Release products and packager."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import tempfile

import hazel as hz


def package_tools(output):
    from internal.packaging import authoring_identity, package, write_archive
    output = output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.authoring-tools-', dir=output) as staging:
        staging = Path(staging)
        root = staging/'HazelAuthoringTools'
        root.mkdir()
        template = package('Nutella', None, staging, 'NutellaRuntime')
        if hz.SYSTEM == 'macos':
            # zipfile extraction discards the executable bits in the signed app.
            hz.run(['ditto', '-x', '-k', template, staging])
        else:
            shutil.unpack_archive(template, staging)
        (staging/f'NutellaRuntime-{hz.SYSTEM}-{hz.ARCHITECTURE}-Release').rename(root/'Runtime')
        inputs = ('scripts/hazel.py', 'scripts/internal/target.py', 'scripts/internal/toolchain.json',
                  'scripts/internal/child_tools.py', 'scripts/internal/authoring.py',
                  'scripts/internal/packaging.py', 'scripts/internal/installed_authoring.py', 'LICENSE')
        for name in inputs:
            source = hz.ROOT/name
            hz.copy_changed(source, root/source.relative_to(hz.ROOT))
        if hz.SYSTEM == 'macos':
            hz.copy_changed(hz.ROOT/'scripts/macos/packaging.py', root/'scripts/macos/packaging.py')
        resources = (root/'Runtime/Nutella.app/Contents/Resources' if hz.SYSTEM == 'macos'
                     else root/'Runtime/Resources')
        # Canonical audit requires the runtime font and resource inventory.
        hz.copy_tree(resources, root/'Hazel/Resources')
        hz.copy_tree(hz.ROOT/'Hazel/Resources/Templates',root/'Hazel/Resources/Templates')
        for product, executable in (('HazelProject', 'HazelProject'+hz.EXECUTABLE_SUFFIX),
                                    ('SpriteAssetAudit', 'SpriteAssetAudit'+hz.EXECUTABLE_SUFFIX),
                                    ('PackageAudit', 'PackageAudit.exe'),
                                    ('Hazel-ScriptCore', 'Hazel-ScriptCore.dll')):
            source = hz.binaries('Release')/product/executable
            target = root/source.relative_to(hz.ROOT)
            hz.copy_changed(source, target)
            if hz.SYSTEM == 'macos' and product in ('HazelProject', 'SpriteAssetAudit'):
                hz.run(['install_name_tool', '-rpath', '@executable_path/mono/lib',
                        '@executable_path/../../../Mono/lib', target])
                hz.run(['codesign', '--force', '--sign', '-', target])
            elif hz.SYSTEM == 'windows' and product in ('HazelProject', 'SpriteAssetAudit'):
                for library in (root/'Runtime').glob('*.dll'):
                    hz.copy_changed(library, target.parent/library.name)
        generator = hz.premake()
        hz.copy_changed(generator, root/generator.relative_to(hz.ROOT))
        hz.copy_changed(generator.parents[2]/'LICENSE.txt', root/'licenses/Premake/LICENSE.txt')
        contrib = generator.parents[2]/'contrib'
        for component in ('zlib', 'mbedtls'):
            hz.copy_changed(contrib/component/'LICENSE', root/'licenses/Premake'/component/'LICENSE')
        for header in ('libzip/zip.h', 'lua/src/lua.h'):
            source = (contrib/header).read_text()
            start = source.rindex('Copyright (C)')
            notice = source[start:source.index('*/', start)]
            (root/'licenses/Premake'/(Path(header).stem+'.txt')).write_text(notice.strip()+'\n')
        python_tools = hz.ROOT/'build/tools/python'
        for source in python_tools.rglob('*'):
            if source.is_file() and '__pycache__' not in source.parts:
                hz.copy_changed(source, root/source.relative_to(hz.ROOT))
        if hz.SYSTEM == 'windows':
            hz.copy_tree(hz.ROOT/'Hazelnut/mono/lib/mono', root/'Hazelnut/mono/lib/mono')
        else:
            prefix = hz.mono_prefix()
            hz.copy_changed(prefix/'bin/mono', root/'Mono/bin/mono')
            if hz.SYSTEM == 'macos':
                from macos.packaging import copy_managed_profile
                copy_managed_profile(prefix, root/'Mono', compiler=True)
                for notice in ('LICENSE', 'COPYING.LIB'):
                    hz.copy_changed(prefix/notice, root/'licenses/Mono'/notice)
            else:
                hz.copy_tree(prefix/'lib/mono', root/'Mono/lib/mono')
            libraries = list((prefix/'lib').glob('*.dylib')) if hz.SYSTEM == 'macos' else [
                library for pattern in ('libmono*.so*', 'libMono*.so*')
                for library in (prefix/'lib').glob(pattern)]
            for library in libraries:
                if library.is_file():
                    hz.copy_changed(library, root/'Mono/lib'/library.name)
            config = prefix/'etc/mono' if hz.SYSTEM == 'macos' else (
                (prefix/'../etc/mono').resolve() if prefix != Path('/usr') else Path('/etc/mono'))
            hz.copy_tree(config, root/'Mono/etc/mono')
        (root/'authoring-tools.json').write_text(json.dumps({
            'version': 1, 'commit': hz.output(['git', '-C', hz.ROOT, 'rev-parse', 'HEAD']), 'platform': hz.SYSTEM, 'architecture': hz.ARCHITECTURE,
            'configuration': 'Release', 'editor': authoring_identity(),
        }, indent=2)+'\n', encoding='utf-8')
        (root/'INSTALL.txt').write_text(
            'Place HazelAuthoringTools beside Hazelnut.app on macOS, or next to the Hazelnut executable on Windows/Linux.\n'
            'Use the editor from the same Release build. Python 3.9+ is resolved by Hazelnut.\n'
            'Script builds use host Make on macOS/Linux or MSBuild and the .NET Framework 4.7.2 targeting pack on Windows.\n',
            encoding='utf-8')
        files = sorted(path for path in root.rglob('*') if path.is_file())
        (root/'TOOL-SHA256SUMS').write_text(''.join(
            digest(path)+'  '+path.relative_to(root).as_posix()+'\n' for path in files), encoding='utf-8')
        bundle = staging/f'HazelAuthoringTools-v1-{hz.SYSTEM}-{hz.ARCHITECTURE}-Release'
        bundle.mkdir()
        root.rename(bundle/root.name)
        return write_archive(bundle, output)


def digest(path):
    result = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            result.update(block)
    return result.hexdigest()


def validate_installation(cache):
    """Reuse verified content until the installation inventory or any input changes."""
    if not cache.is_absolute():
        raise RuntimeError('Installed authoring tools require an absolute writable --authoring-cache')
    root = hz.ROOT.resolve()
    manifest = root/'TOOL-SHA256SUMS'
    inventory = [line.split('  ', 1) for line in manifest.read_text(encoding='utf-8').splitlines()]
    fingerprint = [str(root), digest(manifest), hz.SYSTEM, hz.ARCHITECTURE]
    paths = []
    for expected, name in inventory:
        path = root/name
        if not path.resolve().is_relative_to(root) or not path.is_file():
            raise RuntimeError('Authoring component is incomplete; reinstall matching tools: '+name)
        info = path.stat()
        fingerprint.append([name, info.st_size, info.st_mtime_ns, info.st_ctime_ns, info.st_ino])
        paths.append((expected, path))
    cache.mkdir(parents=True, exist_ok=True)
    stamp = cache/'validated-authoring-tools.json'
    try:
        if json.loads(stamp.read_text(encoding='utf-8')) == fingerprint:
            return
    except (OSError, ValueError):
        pass
    for expected, path in paths:
        if digest(path) != expected:
            raise RuntimeError('Authoring component changed; reinstall matching tools: '+str(path))
    with tempfile.NamedTemporaryFile(mode='w', encoding='utf-8', dir=cache, delete=False) as stream:
        temporary = Path(stream.name)
        json.dump(fingerprint, stream)
    try:
        os.replace(temporary, stamp)
    finally:
        temporary.unlink(missing_ok=True)


def export_installed(project, destination, name):
    from internal.packaging import copy_project, load_project, validate_project, write_archive
    import re
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_-]*', name):
        raise RuntimeError('Choose a portable package name')
    descriptor, config, assets = load_project(project)
    files = validate_project(descriptor, config, assets, include_import_sources=False)
    destination = destination.resolve()
    destination.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.package-', dir=destination) as staging:
        root = Path(staging)/f'{name}-{hz.SYSTEM}-{hz.ARCHITECTURE}-Release'
        from internal.authoring import stage
        stage('Assembling the standalone game')
        shutil.copytree(hz.ROOT/'Runtime', root)
        mac = hz.SYSTEM == 'macos'
        resources = root/'Nutella.app/Contents/Resources' if mac else root
        copy_project(descriptor, assets, resources/'Project' if mac else root, files)
        metadata = resources/'build.json'
        data = json.loads(metadata.read_text(encoding='utf-8'))
        data['project'] = descriptor.name
        metadata.write_text(json.dumps(data, indent=2)+'\n', encoding='utf-8')
        if mac:
            from macos.packaging import sign
            sign(root/'Nutella.app')
            hz.run(['codesign', '--verify', '--deep', '--strict', root/'Nutella.app'])
        stage('Writing the game archive')
        return write_archive(root, destination)
