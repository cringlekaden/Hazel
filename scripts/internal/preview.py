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

PROJECTS = ('Starters/Starter2D', 'Starters/Starter3D', 'VesperPost', 'CairnRelay', 'NightFlight')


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
    shutil.copy2(vendor/'GLFW/bin'/base.name/'GLFW/GLFW.lib', lib)
    for name in ('Hazel', 'ImGui', 'Glad', 'Box2D', 'yaml-cpp', 'HarfBuzz',
                 'UniBreak', 'SheenBidi', 'msdf-atlas-gen', 'msdfgen', 'freetype'):
        shutil.copy2(base/name/(name+'.lib'), lib)
    host = nethost_path(sdk_path(hz.ROOT), hz.SYSTEM, hz.PINS['dotnet'])
    shutil.copy2(base/'Coral.Native/Coral.Native.lib', lib)
    shutil.copy2(host/'nethost.lib', lib)
    hz.copy_changed(host/'nethost.dll', root/'bin/nethost.dll')
    hz.copy_tree(coral_path(hz.ROOT)/'Coral.Native/Include', root/'vendor/Coral/include')
    includes.append('vendor/Coral/include')
    for name in ('shaderc_combined', 'spirv-cross-core', 'spirv-cross-glsl'):
        shutil.copy2(hz.ROOT/'build/dependencies/install'/base.name/'lib'/(name+'.lib'), lib)
    shutil.copy2(base/'Hazel-ScriptCore/Hazel-ScriptCore.dll', lib)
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
postbuildcommands { '{COPYFILE} "' .. sdk .. '/bin/nethost.dll" "%{cfg.targetdir}/nethost.dll"' }
""" % ('{'+', '.join(map(json.dumps, includes))+'}', ', '.join(sorted(json.dumps(p.stem) for p in lib.glob('*.lib')))))
    (root/'INSTALL.txt').write_text('MSVC 2022 x64 Release /MD. In a Premake C++ project include the absolute path to Hazel.lua. Include Hazel.h. Use matching Nutella Resources beside your executable. Hazel.lua stages nethost.dll. See licenses before redistribution.\n')


def check_sdk(root):
    work = root.parent
    (work/'main.cpp').write_text('#include <Hazel.h>\n#include <Hazel/Scripting/ScriptEngine.h>\nint main() { Hazel::Log::Init(); Hazel::ScriptEngine::Shutdown(); }\n')
    (work/'premake5.lua').write_text('workspace "Consumer"\narchitecture "x86_64"\nconfigurations {"Release"}\nproject "Consumer"\nkind "ConsoleApp"\nlanguage "C++"\nfiles {"main.cpp"}\ninclude "'+root.name+'/Hazel.lua"\n')
    subprocess.run([hz.premake(), 'vs2022'], cwd=work, check=True)
    subprocess.run([hz.vs_toolchain()[1], 'Consumer.sln', '/p:Configuration=Release'], cwd=work, check=True)


def check_authoring(root, work, tag, suffix):
    tools = root/'HazelAuthoringTools'
    if any(p.suffix.lower() in ('.pdb', '.mdb') for p in tools.rglob('*')):
        raise RuntimeError('Debug symbols in Release authoring tools')
    project = snapshot('VesperPost', work/'Source', 'VesperPost.hproj')
    cli = [sys.executable, tools/'scripts/hazel.py', '--authoring-cache', work/'cache']
    env = graphics_environment('native')
    env['PATH'] = os.defpath
    with unavailable_sources():
        subprocess.run([*cli, 'authoring-preflight', '--config', 'Release', '--operation', 'export'],
                       cwd=work, env=env, check=True, timeout=90)
        subprocess.run([*cli, 'editor-export', project, '--name', 'Relocated', '--output', work/'Export'],
                       cwd=work, env=env, check=True, timeout=300)
        exported = extract_verified(work/'Export'/('Relocated'+tag+suffix), work)
        if not (exported/'Assets/Scripts/Binaries/VesperPost.dll').is_file():
            raise RuntimeError('Relocated script build missing from export')
        if (exported/'Resources/Scripts/dotnet/sdk').exists() or any((exported/'Assets').rglob('*.csproj')):
            raise RuntimeError('Relocated player contains script build tools')


def publish(smoke, report):
    output = hz.ROOT/'dist'
    downloads = output/'downloads'
    downloads.mkdir()
    suffix = '.zip' if hz.SYSTEM == 'windows' else '.tar.gz'
    tag = f'-{hz.SYSTEM}-{hz.ARCHITECTURE}-Release'
    identity = dict(commit=hz.output(['git','rev-parse','HEAD']), platform=hz.SYSTEM,
                    architecture=hz.ARCHITECTURE, configuration='Release')
    archives = [output/(name+tag+suffix) for name in ('Hazelnut','Nutella')]
    archives += [output/'games'/(name+tag+suffix) for name in PROJECTS[2:]]
    authoring = output/('HazelAuthoringTools-v1'+tag+suffix)
    if hz.SYSTEM == 'windows':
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
            if archive.name.startswith('HazelSDK-'):
                check_sdk(root)
            if archive.name.startswith('NightFlight-'):
                from internal.tests import software_driver
                if hz.SYSTEM == 'windows':
                    for dll in software_driver().glob('*.dll'):
                        shutil.copy2(dll, root)
                with unavailable_sources():
                    smoke('Nutella', root, 'opengl', work, **graphics_environment('software'))
        report(f'- {archive.name} · {archive.stat().st_size:,} bytes')
        for path in (archive, archive.with_name(archive.name+'.sha256')):
            shutil.copy2(path, downloads)
