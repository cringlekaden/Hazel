"""Assemble only the selected Release downloads from a clean CI build."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import hazel as hz
from internal.package_tests import extract_verified, graphics_environment, unavailable_sources
from internal.packaging import licenses, write_archive
from internal.dotnet import coral_path, nethost_path, sdk_path
from internal.testing.projects import snapshot

PROJECTS = ('Starters/Starter2D', 'Starters/Starter3D', 'Platformer', 'EndlessRunner')


def editable(root):
    for project in PROJECTS:
        snapshot(project, root/project)
    shutil.copy2(hz.ROOT/'LICENSE', root)
    shutil.copy2(hz.ROOT/'docs/platforms-and-dependencies.md', root/'Provenance.md')
    (root/'INSTALL.txt').write_text('Open a .hproj in the matching Hazelnut. Build Scripts before Play for scripted projects. Keep the extracted folder writable.\n')


def sdk(root):
    licenses(root)
    base = hz.binaries('Release')
    vendor = hz.ROOT/'Hazel/vendor'
    headers = ['spdlog/include', 'glm/glm', 'imgui', 'entt/include', 'yaml-cpp/include',
               'Box2D/include', 'GLFW/include', 'Glad/include', 'ozz-animation/include',
               'JoltPhysics/Jolt', 'filewatch']
    includes = ['include']
    for source in [hz.ROOT/'Hazel/src', *(vendor/name for name in headers)]:
        prefix = root/'include' if source.name == 'src' else root/'vendor'/source.relative_to(vendor)
        if source.name != 'src':
            includes.append((prefix.parent if source.name in ('glm','Jolt') else prefix).relative_to(root).as_posix())
        for path in source.rglob('*'):
            if path.suffix.lower() in ('.h', '.hpp', '.inl', '.inc', '.hxx', '.ipp'):
                hz.copy_changed(path, prefix/path.relative_to(source))

    lib = root/'lib'
    lib.mkdir()

    def library(name):
        return name+'.lib' if hz.SYSTEM == 'windows' else 'lib'+name+'.a'

    shutil.copy2(vendor/'GLFW/bin'/base.name/'GLFW'/library('GLFW'), lib)
    for name in ('Hazel', 'ImGui', 'Glad', 'Box2D', 'yaml-cpp', 'HarfBuzz',
                 'UniBreak', 'SheenBidi', 'msdf-atlas-gen', 'msdfgen', 'freetype'):
        shutil.copy2(base/name/library(name), lib)
    host = nethost_path(sdk_path(hz.ROOT), hz.SYSTEM, hz.PINS['dotnet'])
    shutil.copy2(base/'Coral.Native'/library('Coral.Native'), lib)
    shutil.copy2(host/library('nethost'), lib)
    hz.copy_tree(coral_path(hz.ROOT)/'Coral.Native/Include', root/'vendor/Coral/include')
    includes.append('vendor/Coral/include')
    for name in ('shaderc_combined', 'spirv-cross-core', 'spirv-cross-glsl'):
        shutil.copy2(hz.ROOT/'build/dependencies/install'/base.name/'lib'/library(name), lib)
    shutil.copy2(base/'Hazel-ScriptCore/Hazel-ScriptCore.dll', lib)
    if hz.SYSTEM == 'linux':
        # GNU ld needs to revisit archives for cyclic static references.
        flags = ' '.join('-I"$sdk/'+name+'"' for name in includes)
        (root/'hazel-c++.sh').write_text(r"""#!/bin/sh
set -eu
sdk=$(cd "$(dirname "$0")" && pwd)
exec g++ -std=c++17 -DHZ_RELEASE -DHZ_PLATFORM_LINUX -DGLM_ENABLE_EXPERIMENTAL -DGLFW_INCLUDE_NONE \
    %s "$@" -Wl,--start-group "$sdk"/lib/*.a -Wl,--end-group \
    $(pkg-config --libs gtk+-3.0) -lGL -lX11 -lXrandr -lXi -lXcursor -lXinerama -pthread -ldl -lm
""" % flags)
        (root/'INSTALL.txt').write_text(
            'Ubuntu 24.04 x86-64 Release, GCC 13. Install the source build prerequisites. '
            'Include Hazel.h and run sh /path/to/hazel-c++.sh main.cpp -o app. '
            'Place matching Nutella Resources beside the executable. Keep the licenses.\n')
        return

    hz.copy_changed(host/'nethost.dll', root/'bin/nethost.dll')
    (root/'Hazel.lua').write_text("""local sdk = _SCRIPT_DIR
cppdialect "C++17"
staticruntime "Off"
runtime "Release"
buildoptions { "/utf-8" }
defines { "HZ_RELEASE", "HZ_PLATFORM_WINDOWS", "GLM_ENABLE_EXPERIMENTAL", "GLFW_INCLUDE_NONE" }
for _, dir in ipairs(%s) do includedirs { sdk .. "/" .. dir } end
libdirs { sdk .. "/lib" }
links { %s }
links { "opengl32", "ws2_32", "winmm", "version", "bcrypt", "psapi", "shell32", "ole32", "uuid", "dbghelp", "comdlg32" }
postbuildcommands { '{COPYFILE} "' .. sdk .. '/bin/nethost.dll" "%%{cfg.targetdir}/nethost.dll"' }
""" % ('{'+', '.join(map(json.dumps, includes))+'}', ', '.join(sorted(json.dumps(p.stem) for p in lib.glob('*.lib')))))
    (root/'INSTALL.txt').write_text('MSVC 2022 x64 Release /MD. In a Premake C++ project include the absolute path to Hazel.lua. Include Hazel.h. Use matching Nutella Resources beside your executable. Hazel.lua stages nethost.dll. See licenses before redistribution.\n')


def check_sdk(root):
    work = root.parent
    (work/'main.cpp').write_text('#include <Hazel.h>\n#include <Hazel/Scripting/ScriptEngine.h>\nint main() { Hazel::Log::Init(); Hazel::ScriptEngine::Shutdown(); }\n')
    if hz.SYSTEM == 'linux':
        subprocess.run(['sh', root/'hazel-c++.sh', 'main.cpp', '-o', 'Consumer'], cwd=work, check=True)
        return
    (work/'premake5.lua').write_text('workspace "Consumer"\narchitecture "x86_64"\nconfigurations {"Release"}\nproject "Consumer"\nkind "ConsoleApp"\nlanguage "C++"\ntargetdir "bin"\nfiles {"main.cpp"}\ninclude "'+root.name+'/Hazel.lua"\n')
    subprocess.run([hz.premake(), 'vs2022'], cwd=work, check=True)
    subprocess.run([hz.vs_toolchain()[1], 'Consumer.sln', '/p:Configuration=Release'], cwd=work, check=True)
    if (work/'bin/nethost.dll').read_bytes() != (root/'bin/nethost.dll').read_bytes():
        raise RuntimeError('SDK consumer is missing the matching native host')


def check_authoring(root, work, tag, suffix):
    tools = root/'HazelAuthoringTools'
    if any(p.suffix.lower() in ('.pdb', '.mdb') for p in tools.rglob('*')):
        raise RuntimeError('Debug symbols in Release authoring tools')
    project = snapshot('Platformer', work/'Source', 'Platformer.hproj')
    cli = [sys.executable, tools/'scripts/hazel.py', '--authoring-cache', work/'cache']
    env = graphics_environment('native')
    env['PATH'] = os.defpath
    with unavailable_sources():
        subprocess.run([*cli, 'authoring-preflight', '--config', 'Release', '--operation', 'export'],
                       cwd=work, env=env, check=True, timeout=90)
        subprocess.run([*cli, 'editor-export', project, '--name', 'Relocated', '--output', work/'Export'],
                       cwd=work, env=env, check=True, timeout=300)
        exported = extract_verified(work/'Export'/('Relocated'+tag+suffix), work)
        if not (exported/'Assets/Scripts/Binaries/Platformer.dll').is_file():
            raise RuntimeError('Relocated script build missing from export')
        if (exported/'Resources/Scripts/dotnet/sdk').exists() or any((exported/'Assets').rglob('*.csproj')):
            raise RuntimeError('Relocated player contains script build tools')


def publish(report):
    output = hz.ROOT/'dist'
    downloads = output/'downloads'
    downloads.mkdir()
    suffix = '.zip' if hz.SYSTEM == 'windows' else '.tar.gz'
    tag = f'-{hz.SYSTEM}-{hz.ARCHITECTURE}-Release'
    if hz.output(['git', 'status', '--porcelain']):
        raise RuntimeError('Release previews require a clean checkout')
    identity = dict(source_dirty=False, commit=hz.output(['git','rev-parse','HEAD']), platform=hz.SYSTEM,
                    architecture=hz.ARCHITECTURE, configuration='Release')
    archives = [output/(name+tag+suffix) for name in ('Hazelnut','Nutella')]
    archives += [output/'games'/(name+tag+suffix) for name in PROJECTS[2:]]
    authoring = output/('HazelAuthoringTools-v1'+tag+suffix)
    archives.append(authoring)
    for name, prepare in [('HazelSDK', sdk), ('Projects', editable)]:
        with tempfile.TemporaryDirectory(dir=output) as tmp:
            root = Path(tmp)/(name+tag)
            root.mkdir()
            prepare(root)
            (root/'build.json').write_text(json.dumps(identity, indent=2))
            archives.append(write_archive(root, output))
    with tempfile.TemporaryDirectory(prefix='Hazel offline authoring ü ') as tmp:
        work = Path(tmp)
        check_authoring(extract_verified(authoring, work), work, tag, suffix)
    report('- Matched authoring component compiled and exported without the source SDK or host build tools')
    for archive in archives:
        with tempfile.TemporaryDirectory(prefix='Hazel clean ') as tmp:
            work = Path(tmp)
            root = extract_verified(archive, work)
            metadata = json.loads((root/'HazelAuthoringTools/Runtime/build.json' if archive == authoring
                                   else root/'build.json').read_text())
            if any(metadata.get(key) != value for key, value in identity.items()):
                raise RuntimeError('Mixed or dirty Release inputs in '+archive.name)
            if archive.name.startswith('HazelSDK-'):
                check_sdk(root)
        report(f'- {archive.name} · {archive.stat().st_size:,} bytes')
        for path in (archive, archive.with_name(archive.name+'.sha256')):
            shutil.copy2(path, downloads)
