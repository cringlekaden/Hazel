"""Package identity. Source and installed exports mutate only their private staging tree."""
from pathlib import Path
import hashlib
import json
import plistlib
import struct
import subprocess
import tempfile
import zlib

WINDOWS_SIZES = (16, 32, 48, 64, 128, 256)
MAC_SIZES = {16: b'icp4', 32: b'icp5', 64: b'icp6', 128: b'ic07', 256: b'ic08',
             512: b'ic09', 1024: b'ic10'}


def ico(images):
    offset = 6 + len(WINDOWS_SIZES) * 16
    entries = []
    for size in WINDOWS_SIZES:
        length = len(images[size])
        entries.append(struct.pack('<BBBBHHII', size % 256, size % 256, 0, 0, 1, 32, length, offset))
        offset += length
    return (struct.pack('<HHH', 0, 1, len(entries)) + b''.join(entries) +
            b''.join(images[size] for size in WINDOWS_SIZES))


def icns(images):
    def element(kind, data):
        return kind + struct.pack('>I', len(data) + 8) + data
    types = list(MAC_SIZES.items()) + [(32, b'ic11'), (64, b'ic12'), (256, b'ic13'), (512, b'ic14')]
    return element(b'icns', b''.join(element(kind, images[size]) for size, kind in types))


def check_art(root, regenerate=False):
    source = root/'docs/brand'
    art = root/'Hazel/Resources/Brand'
    manifest = source/'derivatives.json'
    resource = root/'Hazel/Hazel.ico'
    if regenerate:
        art.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory() as work:
            subprocess.run(['swift', 'scripts/macos/brand.swift', work], cwd=root, check=True)
            for name in ('mark', 'icon', 'wordmark', 'hero'):
                (art/(name+'.png')).write_bytes((Path(work)/(name+'.png')).read_bytes())
            resource.write_bytes(ico({n: (Path(work)/f'icon-{n}.png').read_bytes() for n in WINDOWS_SIZES}))
    files = [resource] + [folder/(name+ext) for folder, ext in ((source, '.svg'), (art, '.png'))
                          for name in ('mark', 'icon', 'wordmark', 'hero')]
    hashes = {p.relative_to(root).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest() for p in files}
    if regenerate:
        manifest.write_text(json.dumps(hashes, indent=2)+'\n', encoding='utf-8')
    elif hashes != json.loads(manifest.read_text(encoding='utf-8')):
        raise RuntimeError('Hazel artwork changed. Regenerate with python3 scripts/internal/branding.py on macOS.')


def png(size, pixels):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind+data))
    stride = size*4
    if len(pixels) != size*stride:
        raise RuntimeError('Incomplete icon from SpriteAssetAudit')
    scanlines = b''.join(b'\0'+pixels[offset:offset+stride] for offset in range(0, len(pixels), stride))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 6, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(scanlines)) + chunk(b'IEND', b''))


def windows_icon(executable, images):
    # Match the neutral icon group in Hazel.rc. Preserve manifests and unrelated resources.
    import ctypes as ct
    from ctypes import wintypes as w
    api = ct.WinDLL('kernel32', use_last_error=True)
    begin = api.BeginUpdateResourceW
    begin.argtypes, begin.restype = [w.LPCWSTR, w.BOOL], w.HANDLE
    update = api.UpdateResourceW
    update.argtypes = [w.HANDLE, ct.c_void_p, ct.c_void_p, w.WORD, ct.c_void_p, w.DWORD]
    end = api.EndUpdateResourceW
    end.argtypes = [w.HANDLE, w.BOOL]
    handle = begin(str(executable), False)
    if not handle:
        raise ct.WinError(ct.get_last_error())
    try:
        group = struct.pack('<HHH', 0, 1, len(WINDOWS_SIZES))
        for index, size in enumerate(WINDOWS_SIZES, start=1):
            data = images[size]
            if not update(handle, 3, index, 0, data, len(data)):
                raise ct.WinError(ct.get_last_error())
            group += struct.pack('<BBBBHHIH', size % 256, size % 256, 0, 0, 1, 32, len(data), index)
        if not update(handle, 14, 101, 0, group, len(group)):
            raise ct.WinError(ct.get_last_error())
    except BaseException:
        end(handle, True)
        raise
    if not end(handle, False):
        raise ct.WinError(ct.get_last_error())


def linux_desktop(root, app, display, image, identifier):
    (root/'Application.png').write_bytes(image)
    # Desktop entries require absolute paths. Resolve them on the destination host.
    name = display.replace('\\', '\\\\').replace('\n', ' ').replace('\r', ' ')
    script = root/'install-desktop.sh'
    script.write_text(r'''#!/bin/sh
set -eu
base=$(CDPATH= cd -P -- "$(dirname -- "$0")" && pwd)
dest="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
mkdir -p "$dest"
execdir=$(printf '%s' "$base" | sed 's/\\/\\\\/g;s/["$`]/\\&/g;s/\\/\\\\/g;s/%/%%/g')
icon=$(printf '%s' "$base" | sed 's/\\/\\\\/g')
{
    printf '%s\n' '[Desktop Entry]' 'Type=Application' 'Terminal=false'
    printf 'Exec="%s/''' + app + r'''"\nIcon=%s/Application.png\n' "$execdir" "$icon"
    cat <<'END_NAME'
Name=''' + name + '\nEND_NAME\n} > "$dest/' + identifier + '.desktop"\n', encoding='utf-8')
    script.chmod(0o755)


def apply_identity(root, app, config=None):
    import hazel as hz
    from internal.authoring import native_environment
    mac = hz.SYSTEM == 'macos'
    resources = root/(app+'.app')/'Contents/Resources' if mac else root/'Resources'
    game = config if app == 'Nutella' else None
    identity = game.get('Application', {}) if game else {}
    display = identity.get('DisplayName') or (game['Name'] if game else app)
    identifier = 'com.kadencringle.hazel.' + app.lower()
    if game:
        stable = game.get('SaveNamespace') or game.get('ScriptProject') or game['Name']
        identifier = 'game.' + hashlib.sha256(str(stable).encode()).hexdigest()[:24]
    reference = identity.get('Icon')
    if reference:
        assets = (resources/'Project' if mac else root)/game['AssetDirectory'].replace('\\', '/')
    else:
        assets, reference = resources, 'Brand/icon.png'
    auditor = hz.binaries('Release')/'SpriteAssetAudit'/('SpriteAssetAudit'+hz.EXECUTABLE_SUFFIX)
    with tempfile.TemporaryDirectory() as work:
        result = subprocess.run([str(auditor), '--icon', str(assets), reference.replace('\\', '/'), work],
                                env=native_environment(), capture_output=True, text=True, encoding='utf-8')
        if result.returncode:
            raise RuntimeError(result.stderr.strip() or 'Application icon generation failed')
        sizes = MAC_SIZES if mac else WINDOWS_SIZES if hz.SYSTEM == 'windows' else (256,)
        images = {n: png(n, (Path(work)/str(n)).read_bytes()) for n in sizes}
    if mac:
        plist = resources.parent/'Info.plist'
        fields = plistlib.loads(plist.read_bytes())
        fields.update(CFBundleDisplayName=display, CFBundleName=display,
                      CFBundleIconFile='Application.icns', CFBundleIdentifier=identifier)
        (resources/'Application.icns').write_bytes(icns(images))
        plist.write_bytes(plistlib.dumps(fields))
    elif hz.SYSTEM == 'windows':
        windows_icon(root/(app+'.exe'), images)
    else:
        linux_desktop(root, app, display, images[256], identifier)


if __name__ == '__main__':
    check_art(Path(__file__).resolve().parents[2], regenerate=True)
