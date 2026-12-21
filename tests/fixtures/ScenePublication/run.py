"""Bounded native Metal or standalone Vulkan scene publication validation."""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zipfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def run(*args, **env):
    subprocess.run(list(map(str, args)), cwd=ROOT, env={**os.environ, **env}, check=True)


def verify(*args, **env):
    result = subprocess.run(list(map(str, args)), cwd=ROOT, env={**os.environ, **env},
                            text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
    print(result.stdout, end='')
    result.check_returncode()
    if 'PASS ' not in result.stdout or any(term in result.stdout.lower() for term in
            ('error:', 'warning:', 'validation error', 'validation warning', 'vuid-', 'gpu fault')):
        raise RuntimeError('Missing result or validation diagnostics')


def metal(t, mode):
    air, lib = t/'proof.air', t/'proof.metallib'
    run('xcrun', '-sdk', 'macosx', 'metal', '-std=metal3.0', '-fno-fast-math',
        '-mmacosx-version-min=27.0', '-Werror', '-c', HERE/'Resolve.metal', '-o', air)
    run('xcrun', '-sdk', 'macosx', 'metallib', air, '-o', lib)
    verify(ROOT/'bin/Release-macos-arm64/MetalM2ASmoke/MetalM2ASmoke', '--graph' if mode == 'graph' else '--publication', lib,
           MTL_DEBUG_LAYER='1', MTL_DEBUG_LAYER_ERROR_MODE='assert', MTL_DEBUG_LAYER_WARNING_MODE='nslog',
           MTL_SHADER_VALIDATION='1')


def shaders(t):
    with (t/'Shaders.h').open('w') as header:
        for name, flags in [('producer', []), ('consumer', ['-DCONSUME'])]:
            path = t/(name + '.spv')
            run('glslc', '--target-env=vulkan1.2', *flags, HERE/'Resolve.comp', '-o', path)
            run('spirv-val', '--target-env', 'vulkan1.2', path)
            words = struct.iter_unpack('<I', path.read_bytes())
            print('constexpr uint32_t ' + name + '[] = {' + ','.join(hex(w[0]) for w in words) + '};', file=header)


def windows(t, zig, archive, include):
    # Cross-build only this fixture. Keep SDK headers and Zig out of the engine build.
    sdk = t/'sdk'
    sdk.mkdir()
    for folder in ('vulkan', 'vk_video'):
        (sdk/folder).symlink_to(include/folder, target_is_directory=True)
    exe = t/'HazelVulkan.exe'
    run(zig, 'c++', '-target', 'x86_64-windows-gnu', '-std=c++17', '-O2', '-DNDEBUG',
        '-I', t, '-isystem', sdk, '-s', HERE/'VulkanPublication.cpp', '-o', exe,
        ZIG_GLOBAL_CACHE_DIR=str(t/'cache'), ZIG_LOCAL_CACHE_DIR=str(t/'local'))
    with zipfile.ZipFile(archive, 'x', compression=zipfile.ZIP_DEFLATED) as out:
        out.write(exe, exe.name)
        out.write(HERE/'Windows.txt', 'Windows.txt')
        out.write(zig.parent/'LICENSE', 'licenses/Zig.txt')
        for folder in ('libcxx', 'libcxxabi', 'libunwind'):
            out.write(zig.parent/'lib'/folder/'LICENSE.TXT', 'licenses/' + folder + '.txt')
        out.write(zig.parent/'lib/libc/mingw/COPYING', 'licenses/MinGW.txt')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=['metal', 'graph', 'rays', 'ray-cost', 'vulkan', 'windows'])
    parser.add_argument('--include', type=Path, default=Path('/usr/local/include' if sys.platform == 'darwin' else '/usr/include'))
    parser.add_argument('--zig', type=Path, help='Path to temporary Zig 0.15.2 compiler for Windows cross-build')
    parser.add_argument('--output', type=Path, help='New Windows zip path')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='hazel-publication-') as tmp:
        t = Path(tmp)
        if args.mode in ('rays', 'ray-cost'):
            validation = '1' if args.mode == 'rays' else '0'
            return verify(ROOT/'bin/Release-macos-arm64/MigrationSceneGPUSmoke/MigrationSceneGPUSmoke',
                          '--rays', t, MTL_DEBUG_LAYER=validation, MTL_SHADER_VALIDATION=validation,
                          MTL_DEBUG_LAYER_ERROR_MODE='assert', MTL_DEBUG_LAYER_WARNING_MODE='nslog')
        if args.mode in ('metal', 'graph'):
            return metal(t, args.mode)
        shaders(t)
        if args.mode == 'windows':
            if not args.zig or not args.output:
                parser.error('windows requires --zig and --output')
            return windows(t, args.zig.resolve(), args.output, args.include.resolve())
        run(os.environ.get('CXX', 'c++'), '-std=c++17', '-Wall', '-Wextra', '-Werror', '-O2',
            '-I', t, '-isystem', args.include.resolve(), HERE/'VulkanPublication.cpp',
            '-o', t/'probe', *([] if sys.platform == 'darwin' else ['-ldl']))
        verify(t/'probe')


if __name__ == '__main__':
    main()
