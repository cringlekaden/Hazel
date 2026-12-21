"""Publish a game only after an independent round trip against its signed file inventory."""
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tarfile
import tempfile
import unicodedata
import zipfile

from internal.dotnet import file_hash


def _nfc(name):
    return unicodedata.normalize('NFC', name)


def validate_names(names):
    """Check files and all implied directories, including aliases on other target volumes."""
    seen = {}
    for name in names:
        parts = name.split('/')
        key = ()
        for index, part in enumerate(parts):
            if (not part or part.endswith((' ', '.')) or
                    re.search(r'[\\:*?"<>|\x00-\x1f\x7f-\x9f\u2028\u2029\ud800-\udfff]', part) or
                    re.match(r'(?i)^(?:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|$)', part)):
                raise RuntimeError('Unsafe game export path: ' + repr(name))
            key += (_nfc(part.casefold()),)
            directory = index < len(parts) - 1
            if key in seen and (not directory or seen[key] != (part, True)):
                raise RuntimeError(f'Game destination collision: {name} conflicts with {seen[key][0]}')
            seen[key] = (part, directory)


def _files(root, *, empty=()):
    if not stat.S_ISDIR(root.lstat().st_mode):
        raise RuntimeError('Expected a real directory: ' + str(root))
    files = {}
    pending = [root]
    while pending:
        for path in pending.pop().iterdir():
            mode = path.lstat().st_mode
            if stat.S_ISDIR(mode):
                if mode & 0o7000 or (not any(path.iterdir()) and path.relative_to(root).as_posix() not in empty):
                    raise RuntimeError('Unexpected empty or special directory: '+str(path))
                pending.append(path)
            elif stat.S_ISREG(mode) and path.lstat().st_nlink == 1:
                files[path.relative_to(root).as_posix()] = path
            else:
                raise RuntimeError('Unexpected link or special file in game: ' + str(path))
    validate_names(files)
    return files


def _record(path):
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1 or info.st_mode & 0o7000:
        raise RuntimeError('Unsafe file type or mode: ' + str(path))
    return {'sha256': file_hash(path, 'sha256'), 'size': info.st_size, 'mode': stat.S_IMODE(info.st_mode)}


def inventory(root, *, empty=()):
    return {name: _record(path) for name, path in sorted(_files(root, empty=empty).items())}


def _compare(expected, actual, stage):
    # A filesystem can decompose Unicode. Only accept canonical equivalence on
    # disk, after checking for aliases. Archive member spelling is exact.
    observed = {_nfc(name): attrs for name, attrs in actual.items()}
    for name, attrs in expected.items():
        entry = observed.pop(_nfc(name), None)
        if entry is None:
            raise RuntimeError(f'{stage} missing file: {name}')
        for field in ('size', 'mode', 'sha256'):
            if entry[field] != attrs[field]:
                raise RuntimeError(f'{stage} {field} mismatch: {name}')
    if observed:
        raise RuntimeError(f'{stage} unexpected file: {min(observed)}')


def _write(archive, tag, files, expected):
    # Emit regular members only. Parent directories are implicit and cannot
    # contribute links, metadata overrides or unreviewed content.
    sources = {_nfc(name): path for name, path in files.items()}
    zip_output = archive.suffix == '.zip'
    with (zipfile.ZipFile(archive, 'x') if zip_output else tarfile.open(archive, 'x:gz')) as package:
        for name, attrs in sorted(expected.items()):
            member = tag + '/' + name
            path = sources[_nfc(name)]
            with path.open('rb') as source:
                if zip_output:
                    info = zipfile.ZipInfo(member)
                    info.create_system = 3
                    info.external_attr = (stat.S_IFREG | attrs['mode']) << 16
                    info.compress_type = zipfile.ZIP_DEFLATED
                    info.file_size = attrs['size']
                    with package.open(info, 'w') as target:
                        shutil.copyfileobj(source, target)
                else:
                    info = tarfile.TarInfo(member)
                    info.mode = attrs['mode']
                    info.size = attrs['size']
                    package.addfile(info, source)


def verify_archive(archive, tag, expected, *, platform, signed_app='Nutella.app', check_extracted=None):
    """Expected includes SHA256SUMS. Never derive the manifest from the archive."""
    wanted = {tag + '/' + name: attrs for name, attrs in expected.items()}
    validate_names(wanted)
    zip_input = archive.suffix == '.zip'
    with tempfile.TemporaryDirectory(prefix='.extract-', dir=archive.parent) as scratch:
        destination = Path(scratch)
        with (zipfile.ZipFile(archive) if zip_input else tarfile.open(archive, 'r:gz')) as package:
            members = {}
            for info in package.infolist() if zip_input else package:
                if zip_input:
                    name = info.orig_filename
                    mode = info.external_attr >> 16
                    regular = (stat.S_ISREG(mode) and info.filename == name
                               and not info.is_dir() and not (info.external_attr & 0x10))
                    size = info.file_size
                else:
                    name, mode, size = info.name, info.mode, info.size
                    regular = info.type == tarfile.REGTYPE and not info.sparse
                if not regular or name not in wanted or name in members:
                    raise RuntimeError(f'Unexpected, duplicate or unsafe archive member: {name!r}')
                if stat.S_IMODE(mode) != wanted[name]['mode'] or size != wanted[name]['size']:
                    raise RuntimeError(f'Archive mode or size mismatch: {name}')
                members[name] = info
            missing = wanted.keys() - members.keys()
            if missing:
                raise RuntimeError('Archive missing file: ' + min(missing))

            # Only use the checked table. No extractall, link handling or
            # platform-specific path sanitization by the archive library.
            for name, info in members.items():
                path = destination/name
                path.parent.mkdir(parents=True, exist_ok=True)
                with (package.open(info) if zip_input else package.extractfile(info)) as source, path.open('xb') as target:
                    shutil.copyfileobj(source, target)
                path.chmod(wanted[name]['mode'])
        _compare(wanted, inventory(destination), 'Extracted game')
        if check_extracted:
            check_extracted(destination/tag)
        if platform == 'macos':
            subprocess.run(['/usr/bin/codesign', '--verify', '--deep', '--strict',
                            destination/tag/signed_app], check=True)


def _publish(archive, checksum, destination, original):
    # A hard link gives create-new semantics even when the destination appears
    # during verification. Publish the archive last, as the completion marker.
    fd = None
    if os.link in os.supports_dir_fd:
        fd = os.open(destination, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        if not os.path.samestat(original, os.fstat(fd) if fd is not None else destination.lstat()):
            raise RuntimeError('Export directory changed during verification')
        sidecar = checksum.name if fd is not None else destination/checksum.name
        target = archive.name if fd is not None else destination/archive.name
        os.link(checksum, sidecar, dst_dir_fd=fd)
        try:
            os.link(archive, target, dst_dir_fd=fd)
        except BaseException:
            if os.path.samestat(checksum.stat(), os.stat(sidecar, dir_fd=fd, follow_symlinks=False)):
                os.unlink(sidecar, dir_fd=fd)
            raise
    finally:
        if fd is not None:
            os.close(fd)


def write_verified_archive(root, destination, expected, *, platform, before_publish=None,
                           signed_app='Nutella.app', check_extracted=None):
    """Bind final bytes and modes to the plan before making any public output."""
    original = destination.lstat()
    if not stat.S_ISDIR(original.st_mode) or destination.resolve().is_relative_to(root.resolve()):
        raise RuntimeError('Choose a real destination outside the staged game')
    validate_names([root.name])
    target = destination/(root.name + ('.tar.gz' if platform == 'linux' else '.zip'))
    sidecar = target.with_name(target.name + '.sha256')
    for path in (target, sidecar):
        if os.path.lexists(path):
            raise RuntimeError('Export already exists. Choose another name or folder: ' + str(path))
    expected = dict(expected)
    expected.pop('SHA256SUMS', None)
    validate_names([*expected, 'SHA256SUMS'])
    files = _files(root)
    files.pop('SHA256SUMS', None)  # The template digest predates project content and re-signing.
    _compare(expected, {name: _record(path) for name, path in files.items()}, 'Staged game')
    with tempfile.TemporaryDirectory(prefix='.verified-game-', dir=destination) as scratch:
        manifest = Path(scratch)/'SHA256SUMS'
        manifest.write_bytes(''.join(attrs['sha256'] + '  ' + name + '\n'
                                     for name, attrs in sorted(expected.items())).encode('utf-8'))
        manifest.chmod(0o644)
        files['SHA256SUMS'] = manifest
        expected['SHA256SUMS'] = _record(manifest)
        archive = Path(scratch)/target.name
        checksum = Path(scratch)/sidecar.name
        _write(archive, root.name, files, expected)
        digest = file_hash(archive, 'sha256')
        summary = f'{digest}  {archive.name}\n'.encode('utf-8')
        checksum.write_bytes(summary)
        try:
            verify_archive(archive, root.name, expected, platform=platform,
                           signed_app=signed_app, check_extracted=check_extracted)
        except (zipfile.BadZipFile, tarfile.TarError) as error:
            raise RuntimeError('Cannot verify the game archive: ' + str(error)) from error
        if before_publish:
            before_publish()
        if checksum.read_bytes() != summary or file_hash(archive, 'sha256') != digest:
            raise RuntimeError('Game archive or checksum changed after verification')
        _publish(archive, checksum, destination, original)
    print('Packaged', target, flush=True)
    return target
