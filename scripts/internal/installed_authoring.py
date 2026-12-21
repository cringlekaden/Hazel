"""Versioned editor tooling built from the existing Release products and packager."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import tempfile

import hazel as hz


def mode_digest(modes):
    return hashlib.sha256(json.dumps(modes, sort_keys=True).encode()).hexdigest()


def package_tools(output):
    from internal.managed_tools import sdk_root
    from internal.packaging import authoring_identity, managed_provenance, package, write_archive
    if hz.SYSTEM == 'macos':
        from internal.metal_delivery import checked_path, verify_packaged
        output = checked_path(output, 'Mac tooling output')
    else:
        output = output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.authoring-tools-', dir=output) as staging:
        staging = Path(staging)
        root = staging/'HazelAuthoringTools'
        root.mkdir()
        if hz.SYSTEM == 'macos':
            from internal.branding import check_art
            from macos.packaging import package as mac_package, shader_generation, check_stage
            check_art(hz.ROOT)
            receipt = shader_generation()
            from internal.mac_inventory import Inputs
            plan = Inputs()
            runtime = {}
            source_checks = []
            template = mac_package('Nutella', None, staging, 'NutellaRuntime', receipt=receipt,
                                   template_manifest=runtime, source_checks=source_checks)
            for name, entry in runtime.items():
                plan.reserve('Runtime/'+name, entry)
            # zipfile extraction discards the executable bits in the signed app.
            hz.run(['ditto', '-x', '-k', template, staging])
        else:
            template = package('Nutella', None, staging, 'NutellaRuntime')
            shutil.unpack_archive(template, staging)
        (staging/f'NutellaRuntime-{hz.SYSTEM}-{hz.ARCHITECTURE}-Release').rename(root/'Runtime')
        inputs = ('scripts/hazel.py', 'scripts/internal/target.py', 'scripts/internal/toolchain.json',
                  'scripts/internal/child_tools.py', 'scripts/internal/authoring.py',
                  'scripts/internal/export_plan.py', 'scripts/internal/export_archive.py', 'scripts/internal/metal_delivery.py',
                  'scripts/internal/branding.py', 'scripts/internal/packaging.py', 'scripts/internal/installed_authoring.py',
                  'scripts/internal/dotnet.py', 'scripts/internal/managed_tools.py', 'LICENSE')
        if hz.SYSTEM == 'macos':
            inputs += ('scripts/macos/packaging.py',)
            for name in inputs:
                plan.add(hz.ROOT/name, name, plan.catalog['fixed'].get(name))
            plan.group('templates')
            plan.group('yaml')
            plan.sdk(True)
            plan.require(hz.binaries('Release')/'Hazelnut/Hazelnut')
        else:
            for name in inputs:
                hz.copy_changed(hz.ROOT/name, root/name)
            hz.copy_tree(hz.ROOT/'Hazel/Resources/Templates', root/'Hazel/Resources/Templates')
        for product, executable in (('HazelProject', 'HazelProject'+hz.EXECUTABLE_SUFFIX),
                                    ('SpriteAssetAudit', 'SpriteAssetAudit'+hz.EXECUTABLE_SUFFIX),
                                    ('PackageAudit', 'PackageAudit.dll'),
                                    ('PackageAudit', 'PackageAudit.deps.json'),
                                    ('PackageAudit', 'PackageAudit.runtimeconfig.json'),
                                    ('Hazel-ScriptCore', 'Hazel-ScriptCore.dll')):
            source = hz.binaries('Release')/product/executable
            target = root/source.relative_to(hz.ROOT)
            if hz.SYSTEM == 'macos':
                plan.add(source, source.relative_to(hz.ROOT).as_posix())
                continue
            hz.copy_changed(source, target)
            if hz.SYSTEM == 'windows' and product in ('HazelProject', 'SpriteAssetAudit'):
                for library in (root/'Runtime').glob('*.dll'):
                    hz.copy_changed(library, target.parent/library.name)
        if hz.SYSTEM == 'macos':
            plan.copy(root)
        else:
            python_tools = hz.ROOT/'build/tools/python'
            for source in python_tools.rglob('*'):
                if source.is_file() and '__pycache__' not in source.parts:
                    hz.copy_changed(source, root/source.relative_to(hz.ROOT))
            sdk = sdk_root()
            for source in sdk.rglob('*'):
                if source.is_file() and source.name != '.hazel-dependency.json' and source.suffix.lower() != '.pdb':
                    hz.copy_changed(source, root/source.relative_to(hz.ROOT))
        metadata = {}
        if hz.SYSTEM == 'macos':
            metadata['modes'] = mode_digest({name: row['mode'] for name, row in plan.expected.items()})
        (root/'authoring-tools.json').write_text(json.dumps({
            **metadata,
            'version': 1, 'commit': hz.output(['git', '-C', hz.ROOT, 'rev-parse', 'HEAD']), 'platform': hz.SYSTEM, 'architecture': hz.ARCHITECTURE,
            'configuration': 'Release', 'editor': authoring_identity(), 'managed_runtime': managed_provenance(),
        }, indent=2)+'\n', encoding='utf-8')
        (root/'INSTALL.txt').write_text(
            'Hazel authoring tools for Apple Silicon, macOS 27 or newer and Metal 4\n\n'
            'Place this entire HazelAuthoringTools folder beside Hazelnut.app from the same Release build.\n'
            'Install Python 3.9 or newer. Script builds and export use the bundled .NET SDK offline.\n'
            'If discovery fails, open Edit > Editor Preferences > Tools > Machine overrides.\n'
            'Select this folder under Build tools folder and the interpreter under Python executable.\n'
            'Save and retry. Keep the tools intact and store your projects elsewhere.\n',
            encoding='utf-8')
        if hz.SYSTEM == 'macos':
            plan.generated(root, 'authoring-tools.json', 'INSTALL.txt')
            plan.check(root)
            files = [root/name for name in sorted(plan.expected)]
        else:
            files = sorted(path for path in root.rglob('*') if path.is_file())
        (root/'TOOL-SHA256SUMS').write_text(''.join(
            digest(path)+'  '+path.relative_to(root).as_posix()+'\n' for path in files), encoding='utf-8')
        bundle = staging/f'HazelAuthoringTools-v1-{hz.SYSTEM}-{hz.ARCHITECTURE}-Release'
        bundle.mkdir()
        root.rename(bundle/root.name)
        if hz.SYSTEM == 'macos':
            from internal.export_archive import write_verified_archive
            plan.generated(bundle/root.name, 'TOOL-SHA256SUMS')
            plan.expected = {root.name+'/'+k: v for k, v in plan.expected.items()}
            app = Path(root.name)/'Runtime/Nutella.app'
            shaders = app/'Contents/Resources/shaders'

            def check_tools():
                plan.check(bundle)
                for check in source_checks:
                    check()
                check_stage(receipt, 'Nutella')
                verify_packaged(bundle/shaders, receipt.hashes, 'Nutella authoring template')

            check_tools()
            return write_verified_archive(
                bundle, output, plan.expected, platform='macos', signed_app=app,
                check_extracted=lambda tree: verify_packaged(tree/shaders, receipt.hashes, 'Nutella tools extraction'),
                before_publish=check_tools)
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
    if hz.SYSTEM == 'macos':
        from internal.export_archive import _files, validate_names
        names = [name for _, name in inventory] + [manifest.name]
        validate_names(names)
        files = _files(root)
        if set(files) != set(names):
            raise RuntimeError('Unexpected or missing authoring tool. Restore the matching tools.')
        modes = {key: stat.S_IMODE(file.lstat().st_mode) for key, file in files.items()
                 if key not in ('authoring-tools.json', 'INSTALL.txt', manifest.name)}
        metadata = json.loads((root/'authoring-tools.json').read_bytes())
        if metadata.get('modes') != mode_digest(modes):
            raise RuntimeError('Authoring tool permissions changed. Restore the matching tools.')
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
