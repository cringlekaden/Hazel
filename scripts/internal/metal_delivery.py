"""The flat runtime Metal directory, shared by the producer and installed tools."""
import hashlib
import os
from pathlib import Path
import re
import stat


def fail(phase, name, reason):
    raise RuntimeError(f'{phase}: shaders/metal/{name} {reason}. Rebuild and restage the matching host or reinstall matching tools.')


def validate_manifest(expected, phase):
    if not isinstance(expected, dict) or not expected:
        fail(phase, '', 'missing shader manifest')
    seen = set()
    for name, digest in expected.items():
        if not isinstance(name, str) or not re.fullmatch(r'[A-Za-z0-9_-]+\.(hzmetal|metallib)', name):
            fail(phase, name, 'unsafe shader path')
        if name.casefold() in seen:
            fail(phase, name, 'duplicate shader path')
        seen.add(name.casefold())
        if not isinstance(digest, str) or not re.fullmatch('[0-9a-f]{64}', digest):
            fail(phase, name, 'invalid SHA-256')
    return expected


def checked_path(path, phase):
    """Reject linked parents too, allowing Darwin's system temporary aliases."""
    path = Path(path).absolute()
    if path.parts[1:2] in (('tmp',), ('var',)) and Path('/'+path.parts[1]).is_symlink():
        path = Path('/private') / path.relative_to('/')
    if '..' in path.parts or path.resolve() != path or path.is_symlink():
        fail(phase, path.name, 'linked or escaped path')
    return path


def file_digest(path, phase):
    try:
        info = path.lstat()
    except FileNotFoundError:
        fail(phase, path.name, 'missing file')
    if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
        fail(phase, path.name, 'linked or non-regular file')
    with os.fdopen(os.open(path, os.O_RDONLY | os.O_NOFOLLOW), 'rb') as source:
        if not os.path.samestat(info, os.fstat(source.fileno())):
            fail(phase, path.name, 'changed while opening')
        return hashlib.sha256(source.read()).hexdigest()


def scan(root, allowed, phase):
    """Read only known files. A partial previous generation may be rebuilt."""
    root = checked_path(root, phase)
    if not root.is_dir():
        fail(phase, '', 'missing shader directory')
    actual = {}
    for path in sorted(root.iterdir()):
        if path.name not in allowed:
            fail(phase, path.name, 'unexpected file or collision')
        actual[path.name] = file_digest(path, phase)
    return actual


def verify(root, expected, phase, *, sidecars=()):
    validate_manifest(expected, phase)
    actual = scan(root, expected.keys() | set(sidecars), phase)
    for name, digest in expected.items():
        if name not in actual:
            fail(phase, name, 'missing file')
        if actual[name] != digest:
            fail(phase, name, 'SHA-256 mismatch')
    return {name: actual[name] for name in expected}


def verify_packaged(root, expected, phase):
    """An installed engine shader tree has only binaries and the XeGTAO notice."""
    root = checked_path(root, phase)
    for directory, names in ((root, {'metal', 'XeGTAO'}), (root/'XeGTAO', {'LICENSE'})):
        checked_path(directory, phase)
        if not directory.is_dir():
            raise RuntimeError(f'{phase}: missing {directory.name}. Rebuild the package.')
        difference = {p.name for p in directory.iterdir()} ^ names
        if difference:
            raise RuntimeError(f'{phase}: invalid shader tree at {directory.name}/{min(difference)}. Rebuild the package.')
    file_digest(root/'XeGTAO/LICENSE', phase)
    return verify(root/'metal', expected, phase)
