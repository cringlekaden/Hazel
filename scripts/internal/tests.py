"""Sequential regression runner, for CPU and Metal 4 suites."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
import hazel as hz


def launcher_checks():
    """Exercise the dispatcher before staging or window creation."""
    from contextlib import nullcontext
    from unittest.mock import patch
    import sys
    def command(arguments, system='macos'):
        with patch.object(hz,'SYSTEM',system), patch.object(sys,'argv',['hazel.py','run',*arguments]), patch.object(hz,'build_lock',return_value=nullcontext()), patch.object(hz,'stage'), patch.object(hz,'run') as execute:
            hz.main()
            return list(map(str,execute.call_args.args[0]))
    project=hz.ROOT/'examples/RenderingReference/RenderingReference-IBLQuality-Photo.hproj'
    editor=command(['Hazelnut','--metal','--no-restore','--project',str(project)])
    if editor[1:] != ['--metal','--no-restore',str(project.resolve())]:
        raise RuntimeError('Editor backend/restore arguments were not forwarded before startup')
    if '--metal' not in command(['Nutella','--metal']):raise RuntimeError('Runtime Metal selector was not forwarded')
    if '--metal' in command(['Hazelnut']):raise RuntimeError('Default editor backend changed')
    if '--automatic' not in command(['Hazelnut','--automatic']):
        raise RuntimeError('Automatic override was not forwarded')
    for options in (['--metal','--automatic'],['--metal','--metal-renderer2d']):
        try:command(['Nutella',*options])
        except RuntimeError as error:
            if 'one backend' not in str(error):raise
        else:raise RuntimeError('Conflicting backend overrides were accepted')
    for system in ('windows','linux'):
        try:command(['Hazelnut'],system)
        except RuntimeError as error:
            if 'requires' not in str(error):raise
        else:raise RuntimeError('Graphics launch silently accepted on '+system)
    print('PASS: launcher forwards explicit Metal/editor restoration policy, preserves default and rejects unsupported platform launches (mocked command policy; not native platform execution)',flush=True)


def typography_inputs(working):
    """Pinned CPU-only fixtures never become application/game resources."""
    from internal.packaging import FREETYPE, licenses
    expected={'DejaVuSans.ttf':'7da195a74c55bef988d0d48f9508bd5d849425c1770dba5d7bfc6ce9ed848954',
              'LICENSE-DejaVu.txt':'7a083b136e64d064794c3419751e5c7dd10d2f64c108fe5ba161eae5e5958a93'}
    for file, digest in expected.items():
        source=hz.ROOT/'tests/fixtures/typography'/file
        if hashlib.sha256(source.read_bytes()).hexdigest()!=digest:
            raise RuntimeError('Typography reference bytes changed: '+file)
    hz.copy_tree(hz.ROOT/'tests/fixtures/typography',working/'typography')
    for source in ('Hazel/vendor/libunibreak/src/GraphemeBreakTest.txt',
                   'Hazel/vendor/libunibreak/src/LineBreakTest.txt',
                   'Hazel/vendor/SheenBidi/Tools/Unicode/BidiCharacterTest.txt'):
        file=hz.ROOT/source
        if '17.0.0' not in file.read_text(encoding='utf-8').splitlines()[0]:
            raise RuntimeError('Unexpected Unicode conformance version: '+source)
        hz.copy_changed(file,working/'typography'/file.name)
    package=working/'notice-closure';licenses(package)
    for name,file in (('harfbuzz','COPYING'),('libunibreak','LICENCE'),('SheenBidi','LICENSE')):
        if (package/'licenses/vendor'/name/file).read_bytes()!=(hz.ROOT/'Hazel/vendor'/name/file).read_bytes():
            raise RuntimeError('Typography notice closure mismatch: '+name)
    unicode='scripts/dependencies/licenses/typography/LICENSE-Unicode.txt'
    if (package/'licenses/typography/LICENSE-Unicode.txt').read_bytes()!=(hz.ROOT/unicode).read_bytes():
        raise RuntimeError('Unicode notice closure mismatch')
    ft = hz.ROOT/'Hazel/vendor'/FREETYPE
    vendor = package/'licenses/vendor'
    for path in ('LICENSE.TXT', 'docs/FTL.TXT', 'docs/GPLv2.TXT', 'src/bdf/README', 'src/pcf/README'):
        if (vendor/FREETYPE/path).read_bytes() != (ft/path).read_bytes():
            raise RuntimeError('FreeType notice mismatch: '+path)
    if 'work of the FreeType Team' not in (package/'licenses/typography/NOTICE.md').read_text(encoding='utf-8'):
        raise RuntimeError('Missing FreeType product credit')
    for name, markers in (
            ('stb_image', ('Sean Barrett', 'ALTERNATIVE A', 'ALTERNATIVE B')),
            ('spdlog/fmt', ('Victor Zverovich', 'Optional exception')),
            (FREETYPE+'/src/base', ('Computing Research Labs', 'Francesco Zappa Nardelli')),
            (FREETYPE+'/src/gzip', ('Jean-loup Gailly', 'Mark Adler'))):
        notice = (vendor/name/'HEADER-NOTICE.txt').read_text(encoding='utf-8')
        if not all(marker in notice for marker in markers) or '#include' in notice:
            raise RuntimeError('Bad inline notice: '+name)
    if any(file.name=='DejaVuSans.ttf' for file in package.rglob('*')):
        raise RuntimeError('Test-only face leaked into application closure')
    print('PASS: pinned test face/Unicode versions and linked typography notice closure; no fixture font shipped',flush=True)


def sdk_readiness_checks(working, configuration):
    """Production preflight with controlled SDK paths, without changing host SDKs."""
    from unittest.mock import patch
    from internal.authoring import preflight
    from internal import managed_tools
    preflight('scripts',configuration)
    incomplete=working/'Missing .NET SDK é'
    with patch.object(managed_tools, 'sdk_root', return_value=incomplete):
        try: preflight('scripts',configuration)
        except RuntimeError as error:
            assert str(incomplete) in str(error),str(error)
        else: raise RuntimeError('Missing private SDK silently fell back to a global runtime')
    if hz.SYSTEM == 'macos':
        env=os.environ.copy();env['PATH']='/usr/bin:/bin'
        hz.run([hz.binaries(configuration)/'MacOSSDKIntegration/MacOSSDKIntegration',hz.ROOT,working/'sdk','initial'],env=env)
        hz.run([hz.binaries(configuration)/'MacOSPlatformServices/MacOSPlatformServices'],env=env)


def authoring_checks(working,configuration):
    """Exercise the same transactional project service invoked by editor jobs."""
    import yaml
    from internal.authoring import create_project
    from internal.child_tools import prepare
    destination=working/'New project space é'
    saved_path=os.environ.get('PATH','')
    try:
        os.environ['PATH']=''
        prepare(['git','cmd'] if hz.SYSTEM=='windows' else ['git','make'])
        create_project('A portable garden é','GardenProbe',destination)
        assert not (destination/'Assets/Scripts/Binaries/GardenProbe.dll').exists()
        hz.script_build(destination/'GardenProbe.hproj',configuration)
    finally:os.environ['PATH']=saved_path
    descriptor=destination/'GardenProbe.hproj'
    config=yaml.safe_load(descriptor.read_text(encoding='utf-8'))['Project']
    scene=yaml.safe_load((destination/'Assets/Scenes/Start.hazel').read_text(encoding='utf-8'))
    assert config['StartScene']=='Scenes/Start.hazel' and config['ScriptModulePath']=='Scripts/Binaries/GardenProbe.dll'
    assert (destination/'Assets'/config['ScriptModulePath']).is_file()
    assert any(e.get('CameraComponent',{}).get('Primary') for e in scene['Entities'])
    original=descriptor.read_bytes()
    try:create_project('Overwrite','GardenProbe',destination)
    except RuntimeError:pass
    else:raise RuntimeError('New Project overwrote an existing destination')
    assert descriptor.read_bytes()==original
    failed=working/'Failed project'
    compiler=hz.script_build
    def fail(*args):raise RuntimeError('Controlled initial assembly failure')
    try:
        hz.script_build=fail
        try:create_project('Compiler failure','FailureProbe',failed,build=True)
        except RuntimeError:pass
        else:raise RuntimeError('Controlled script build failure was not reported')
    finally:hz.script_build=compiler
    assert (failed/'FailureProbe.hproj').is_file() and not (failed/'Assets/Scripts/Binaries/FailureProbe.dll').exists()
    print('PASS: canonical native creation without PATH, uncompiled editing contract, later build, existing destination and failed-build content retention',flush=True)


def test(configuration, profile='native', suite='all', only=None):
    started = time.monotonic()
    records=json.loads((hz.ROOT/'scripts/internal/testing/native-tests.json').read_text())
    core_cpu = suite == 'cpu' or hz.SYSTEM != 'macos'
    selected = [row for row in records
                if (suite == 'all' or row['graphics'] == (suite == 'graphics') or
                    (suite == 'cpu' and row['name'] == 'CoreSmoke'))
                and (not only or row['name'] in only)]
    names = [row['name'] for row in selected]
    if hz.SYSTEM != 'macos' and any(row['graphics'] and row['name'] != 'CoreSmoke' for row in selected):
        raise RuntimeError('Graphics tests require Apple Silicon macOS with Metal 4. Select --suite cpu for this host.')
    if not names:raise RuntimeError('Selected tests are absent from the requested suite')
    timings = {'configuration': configuration, 'suite': suite, 'selected': names, 'tests': {}, 'products': {}}
    global_checks = not only and suite != 'graphics'
    if global_checks:launcher_checks()
    else:print('NOT EXECUTED: global launcher/SDK/authoring acceptance (focused or graphics partition); full and CPU suites retain these checks', flush=True)
    base=hz.binaries(configuration)
    logs=hz.ROOT/'build/testing/logs';logs.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='hazel tests space-é-') as temporary:
        working=Path(temporary)
        hz.yaml_tools()
        if global_checks:
            sdk_readiness_checks(working,configuration);authoring_checks(working,configuration)
        graphics = hz.SYSTEM == 'macos' and any(row['graphics'] and
            not (row['name'] == 'CoreSmoke' and core_cpu) for row in selected)
        hz.copy_tree(hz.ROOT/'Hazel/Resources',working/'assets',exclude='shaders/metal' if graphics else None)
        if graphics:
            from macos.metal_shaders import stage_artifacts
            stage_artifacts(configuration, working/'assets/shaders/metal')
        if hz.SYSTEM == 'macos' and 'EditorSmoke' in names:
            # Exercise the packaged editor selection, including preview lighting.
            from internal.mac_inventory import Inputs
            editor = Inputs()
            editor.group('editor', remove='Hazelnut/Resources/')
            editor.copy(working/'assets')
        else:
            hz.copy_tree(hz.ROOT/'Hazelnut/Resources/Icons',working/'assets/Icons')
            hz.copy_changed(hz.ROOT/'Hazelnut/Resources/imgui.ini',working/'assets/imgui.ini')
            if 'EditorSmoke' in names:
                hz.copy_tree(hz.ROOT/'Hazelnut/Resources/MaterialStudio/v1',working/'assets/MaterialStudio/v1')
        hz.copy_tree(hz.ROOT/'tests/fixtures/assets',working/'assets')
        typography_inputs(working)
        hz.copy_tree(hz.ROOT/'tests/fixtures/AuthoringProject',working/'AuthoringProject')
        if 'SceneFoundationSmoke' in names:
            hz.copy_tree(hz.ROOT/'tests/fixtures/CapsuleCourse',working/'CapsuleCourse')
        hz.copy_changed(base/'MigrationManagedFixture/MigrationManagedFixture.dll',working/'AuthoringProject/Assets/Scripts/Binaries/Regression.dll')
        focused_editor = (os.environ.get('HAZEL_TEST_SCRIPT_FAULT') or
                          os.environ.get('HAZEL_TEST_RETAINED_SCRIPTS') or
                          os.environ.get('HAZEL_TEST_IMPORT_RECOVERY') or
                          os.environ.get('HAZEL_TEST_EDITOR_CLOSE_PROJECT') or
                          os.environ.get('HAZEL_TEST_EDITOR_SWITCH_PROJECT'))
        if hz.SYSTEM=='macos' and 'EditorSmoke' in names and not focused_editor:
            # Test the committed tutorial, never an owner's in-progress project.
            from internal.testing.projects import snapshot
            tutorial=snapshot('Tutorial',working/'tutorial','Tutorial.hproj')
            hz.script_build(tutorial,configuration)
        from internal.testing.projects import snapshot, snapshot_studio
        reference=snapshot('RenderingReference',working/'rendering-reference','RenderingReference.hproj')
        env=os.environ.copy()
        env['HAZEL_RENDERING_REFERENCE_PROJECT']=str(reference)
        env['HAZEL_RESOURCES']=str(working/'assets')
        env['HAZEL_DOTNET']=str(hz.ROOT/'build/dependencies/dotnet')
        env['HAZEL_CORAL']=str(base/'Coral.Managed')
        env['HAZEL_SAVE_ROOT']=str(working/'saves')
        if hz.SYSTEM=='macos':
            if 'EditorSmoke' in names and not focused_editor:
                env['HAZEL_FINAL_UI_PROJECT']=str(tutorial)
        private=working/'executables';private.mkdir()
        if hz.SYSTEM=='windows':
            from internal import dotnet
            host=dotnet.nethost_path(dotnet.sdk_path(hz.ROOT),hz.SYSTEM,hz.PINS['dotnet'])
            hz.copy_changed(host/'nethost.dll',private/'nethost.dll')
        if 'SceneFoundationSmoke' in names:
            from internal.import_checks import reference_imports
            reference_imports(configuration, working, env)
        if 'RuntimeSessionSmoke' in names:
            showcase=snapshot_studio(working/'rendering-showcase')
            env['HAZEL_RENDERING_SHOWCASE_PROJECT']=str(showcase)
        timings['setupSeconds'] = time.monotonic()-started
        for name in names:
            test_started = time.monotonic()
            target='Migration'+name;suffix='.exe' if hz.SYSTEM=='windows' else ''
            executable=base/target/(target+suffix)
            if not executable.is_file():raise RuntimeError('Missing '+target+'; run build --tests first')
            if hz.SYSTEM=='windows': hz.copy_changed(executable,private/executable.name);executable=private/executable.name
            command=[executable]
            if name == 'CoreSmoke' and core_cpu:
                command.append('--cpu')
            if name in ('SpriteSmoke','CoralSmoke','SceneSmoke','SceneGPUSmoke','RuntimeSessionSmoke'):command += [base/'Hazel-ScriptCore/Hazel-ScriptCore.dll',base/'MigrationManagedFixture/MigrationManagedFixture.dll']
            if name=='SceneSmoke':
                from internal.managed_tools import compile_project
                fixture = working/'invalid-callback'
                (fixture/'Source').mkdir(parents=True, exist_ok=True)
                (fixture/'Source/Bad.cs').write_text('public class Bad : Hazel.Entity { void OnUpdate(double dt) {} }\n', encoding='utf-8')
                invalid = compile_project(fixture, command[1], 'InvalidCallback', configuration, fixture)
                command.append(invalid/'InvalidCallback.dll')
            if name=='EditorSmoke':
                helper=base/'HazelProject'/('HazelProject'+hz.EXECUTABLE_SUFFIX)
                hz.copy_changed(helper,executable.parent/helper.name)
                command += [base/'Hazel-ScriptCore/Hazel-ScriptCore.dll',base/'MigrationManagedFixture/MigrationManagedFixture.dll',working]
            env['HAZEL_DATA']=str(working/'data'/name)
            log=logs/f'{hz.SYSTEM}-{configuration}-{profile}-{name}.log'
            print('TEST',name,flush=True)
            limit = 600 if name == 'EditorSmoke' and configuration == 'Debug' else 240
            with log.open('w', encoding='utf-8') as out:
                try:
                    result = subprocess.run(list(map(str, command)), cwd=working, env=env,
                                            stdout=out, stderr=subprocess.STDOUT, timeout=limit)
                except subprocess.TimeoutExpired as error:
                    out.flush()
                    print(log.read_text(errors='replace'), flush=True)
                    raise RuntimeError(f'{name} timed out after {limit}s; log: {log}') from error
            timings['tests'][name] = {'seconds': time.monotonic()-test_started, 'returncode': result.returncode}
            timings['wallSeconds'] = time.monotonic()-started
            (logs/f'{hz.SYSTEM}-{configuration}-{profile}-timings.json').write_text(json.dumps(timings, indent=2)+'\n')
            if result.returncode:
                print(log.read_text(errors='replace'));raise RuntimeError(f'{name} failed ({result.returncode}); log: {log}')
            evidence=log.read_text(errors='replace')
            if 'PASS:' not in evidence:raise RuntimeError('Missing acceptance evidence: '+str(log))
            if name=='RuntimeSessionSmoke' and 'PASS: Rendering Reference Core_v1' not in evidence:raise RuntimeError('Rendering Reference check did not execute: '+str(log))
            if name=='RuntimeSessionSmoke':
                # Exercise the real player CLI as well as RuntimeSession. The
                # committed reference intentionally has no compiled assembly.
                if (reference.parent/'Assets/Scripts/Binaries/RenderingReference.dll').exists():
                    raise RuntimeError('Reference product fixture unexpectedly has a script module')
                player=base/'Nutella'/('Nutella'+suffix)
                if hz.SYSTEM=='windows':hz.copy_changed(player,private/player.name);player=private/player.name
                for case in ('Orthographic','Perspective'):
                    descriptor=reference if case=='Orthographic' else reference.parent/'RenderingReference-Perspective.hproj'
                    product_env=env.copy();product_env['HAZEL_DATA']=str(working/'data'/('ReferencePlayer-'+case))
                    product_log=logs/f'{hz.SYSTEM}-{configuration}-{profile}-RenderingReference-{case}-Player.log'
                    product_started=time.monotonic()
                    with product_log.open('w',encoding='utf-8') as out:
                        product=subprocess.run(list(map(str,[player,'--smoke-test','--metal','--project',descriptor])),cwd=working,env=product_env,stdout=out,stderr=subprocess.STDOUT,timeout=120)
                    timings['products'][case]={'seconds':time.monotonic()-product_started,'returncode':product.returncode}
                    product_text=product_log.read_text(errors='replace')
                    if product.returncode or 'SMOKE: 60 rendered frames' not in product_text or 'SMOKE PASS: application teardown completed' not in product_text:
                        raise RuntimeError('Rendering Reference content-only player failed: '+str(product_log)+'\n'+product_text)
                print('PASS: actual Nutella Core_v1 orthographic/perspective startup, 60 rendered frames and teardown without a script module',flush=True)
            if name=='EditorSmoke' and env.get('HAZEL_TEST_SCRIPT_FAULT'):
                if 'PASS: script fault '+env['HAZEL_TEST_SCRIPT_FAULT']+',' not in evidence:
                    raise RuntimeError('Script initialization recovery did not complete: '+str(log))
            if name=='EditorSmoke' and env.get('HAZEL_TEST_IMPORT_RECOVERY'):
                if 'PASS: native import recovery and open metadata replacement' not in evidence:
                    raise RuntimeError('Import recovery did not complete: '+str(log))
            if name=='EditorSmoke' and env.get('HAZEL_TEST_RETAINED_SCRIPTS'):
                if 'PASS: retained generation warning, refused switch and saved scene and project before close' not in evidence:
                    raise RuntimeError('Selected editor retention recovery did not complete: '+str(log))
            if name=='EditorSmoke' and env.get('HAZEL_TEST_EDITOR_SWITCH_PROJECT'):
                if 'PASS: switched projects in the native editor and rendered the new scene' not in evidence:
                    raise RuntimeError('Selected editor project switch did not complete: '+str(log))
            if name=='EditorSmoke' and env.get('HAZEL_FINAL_UI_PROJECT'):
                tutorial='PASS: native tutorial Inspector, composed creation/duplicate/delete/property undo, prefab instantiate, save/reopen and repeated Play/Stop in a private project'
                if tutorial not in evidence:raise RuntimeError('Selected tutorial authoring did not execute: '+str(log))
                print(tutorial,flush=True)
        timings['wallSeconds']=time.monotonic()-started
        (logs/f'{hz.SYSTEM}-{configuration}-{profile}-timings.json').write_text(json.dumps(timings, indent=2)+'\n')
        print(f'PASS: {configuration} {profile} {suite}, {len(names)} sequential regression executables')
        if suite=='cpu':print('NOT EXECUTED: graphics, native editor authoring and application/package desktop acceptance (CPU subset selected)',flush=True)
        if only:print('NOT EXECUTED: unselected regression executables (--only selected)',flush=True)
