"""Apple-driver regressions and safely isolated local package qualification."""
import os
import json
import plistlib
from pathlib import Path
import subprocess
import tempfile
import time

import hazel as hz
from internal.testing.projects import snapshot, snapshot_studio


def native_profile(profile):
    if profile!='native':raise RuntimeError('macOS requires the real Apple OpenGL driver; Mesa profiles are unsupported')


def native_console(destination):
    registry=plistlib.loads(subprocess.check_output(['ioreg','-a','-l','-d1']))
    if isinstance(registry,list):registry=registry[0]
    console={key:registry.get(key) for key in ('IOConsoleLocked','IOConsoleUsers')}
    destination.parent.mkdir(parents=True,exist_ok=True)
    destination.write_text(json.dumps(console,indent=2)+'\n')
    if console['IOConsoleLocked'] is not False or not any(
            s.get('kCGSSessionOnConsoleKey') and s.get('kCGSessionLoginDoneKey') and
            s.get('kCGSSessionUserIDKey')==os.getuid() and not s.get('CGSSessionScreenIsLocked')
            for s in console.get('IOConsoleUsers') or []):
        raise RuntimeError('BLOCKED: intended native GUI console is locked or unavailable')


def environment(working,resources):
    from internal.package_tests import graphics_environment
    env=graphics_environment('native')
    for key in ('DYLD_LIBRARY_PATH','DYLD_FALLBACK_LIBRARY_PATH','HAZEL_FINAL_UI_PROJECT'):env.pop(key,None)
    scripts=resources/'Scripts'
    env.update(HAZEL_RESOURCES=str(resources), HAZEL_DOTNET=str(scripts/'dotnet'), HAZEL_CORAL=str(scripts),
               HAZEL_DATA=str(working/'profile'),
               HAZEL_SAVE_ROOT=str(working/'saves'),PATH='/usr/bin:/bin')
    return env


def logged(command,working,env,log,timeout=600):
    log.parent.mkdir(parents=True,exist_ok=True)
    print('TEST',log.stem,flush=True)
    with log.open('w',encoding='utf-8') as stream:
        result=subprocess.run(list(map(str,command)),cwd=working,env=env,stdout=stream,stderr=subprocess.STDOUT,timeout=timeout)
    evidence=log.read_text(errors='replace')
    if result.returncode or 'PASS:' not in evidence:
        raise RuntimeError('Qualification failed: '+str(log)+'\n'+evidence)
    return evidence


def games(configuration,profile,packages,output):
    native_profile(profile)
    if packages:return packaged_games(output)
    from internal.game_tests import model_tests,GAMES
    model_tests(configuration)
    logs=hz.ROOT/'build/testing/games'/f'{configuration}-native'
    with tempfile.TemporaryDirectory(prefix='Hazel games é ') as folder:
        working=Path(folder)
        projects={name:snapshot(name,working/name,name+'.hproj') for name in GAMES}
        for project in projects.values():hz.script_build(project,configuration)
        base=hz.binaries(configuration)
        env=environment(working,base/'Nutella/Resources')
        evidence=logged([base/'MigrationExampleGamesSmoke/MigrationExampleGamesSmoke',projects['Platformer'],projects['EndlessRunner'],
                        logs/'captures',projects['Tutorial']],working,env,logs/'RuntimeSmoke.log')
        print('\n'.join(line for line in evidence.splitlines() if line.startswith('PASS:')),flush=True)
    print('PASS: native Apple example startup/render/UI/transition fixtures; product desktop interaction is separate acceptance',flush=True)


def packaged_games(output):
    from internal.game_tests import GAMES
    from internal.package_tests import extract_verified
    from macos.packaging import sign
    logs=hz.ROOT/'build/testing/games/Release-native'
    with tempfile.TemporaryDirectory(prefix='Hazel extracted games ü ') as folder:
        working=Path(folder);cwd=working/'unrelated cwd';cwd.mkdir()
        projects={};contents=None
        for name in GAMES:
            root=extract_verified(output/f'{name}-macos-arm64-Release.zip',working)
            app=root/'Nutella.app';hz.run(['codesign','--verify','--deep','--strict',app])
            projects[name]=next((app/'Contents/Resources/Project').glob('*.hproj'))
            if contents is None:contents=app/'Contents'
        probe=contents/'MacOS/MigrationExampleGamesSmoke'
        hz.copy_changed(hz.binaries('Release')/'MigrationExampleGamesSmoke/MigrationExampleGamesSmoke',probe)
        sign(probe)
        env=environment(working,contents/'Resources');env['DYLD_PRINT_LIBRARIES']='1'
        text=logged(isolation_command([probe,projects['Platformer'],projects['EndlessRunner'],working/'captures',
                    projects['Tutorial']]),cwd,env,logs/'PackagedRuntimeSmoke.log')
        if any(str(hz.ROOT) in line or '/opt/homebrew/' in line for line in text.splitlines() if line.startswith(('dyld[','LOADED_IMAGE '))):
            raise RuntimeError('Packaged example fixture loaded producer native libraries')
        print('\n'.join(line for line in text.splitlines() if line.startswith('PASS:')),flush=True)
        hz.copy_tree(working/'captures',logs/'packaged captures')
    print('PASS: both extracted games and UI fixture, packaged runtime/resources, real Apple rendering and native startup/UI/scene-transition checks with source/SDK denied',flush=True)


def isolation_command(command,source_sdk=None,metal=False):
    # A per-process read restriction, never renaming/hiding real SDKs or changing
    # global security settings. Children inherit it, including runtime dlopens.
    import json
    roots=[hz.ROOT.resolve(),Path('/opt/homebrew'),Path('/usr/local/Cellar'),
           Path('/usr/local/share/dotnet'),Path('/usr/share/dotnet')]
    if source_sdk is not None:roots.append(source_sdk.resolve())
    profile='(version 1)(allow default)'+''.join('(deny file-read* (subpath '+json.dumps(str(p),ensure_ascii=False)+'))' for p in roots)
    if metal:
        # System Metal driver compilation is required; developer CLI shader
        # compilers and external Metal authoring sources are not runtime dependencies.
        # Shipped GLSL remains readable for OpenGL and artifact identity checks.
        profile += '(deny process-exec (literal "/usr/bin/xcrun") (regex #"/(metal|metallib)$"))'
        profile += '(deny file-read* (regex #"\\.metal$"))'
    return ['/usr/bin/sandbox-exec','-p',profile,*map(str,command)]


def product_acceptance(name,bundle,working,logs,source_sdk,interactive=False,metal=False,automatic=False,default=False,
                       force_cooked_rgba8=False):
    from internal.package_tests import graphics_environment
    env=graphics_environment('native')
    for key in list(env):
        if key.startswith(('HAZEL_', 'DYLD_', 'MTL_')):env.pop(key,None)
    env.update(DEVELOPER_DIR='/nonexistent',HAZEL_DATA=str(working/'profile'),HAZEL_SAVE_ROOT=str(working/'saves'),PATH='/usr/bin:/bin')
    # Exercise the installed resource and private runtime paths.
    mode=('Desktop' if interactive else 'Smoke')+('-Default' if default else '-Automatic' if automatic else '-Metal' if metal else '-OpenGL')
    backend=[] if default else ['--automatic'] if automatic else ['--metal'] if metal else ['--opengl']
    if metal:env.update(HAZEL_METAL_TRACE='1',MTL_DEBUG_LAYER='1',MTL_SHADER_VALIDATION='1')
    if force_cooked_rgba8:
        env['HAZEL_FORCE_RGBA8_TEXTURES']='1'
        mode+='-ForcedRGBA8'
    log=logs/(name+'-'+mode+'.log')
    native_console(logs/(name+'-'+mode+'-console.json'))
    if interactive:
        print('INTERACTIVE:',name,'— source/SDK-isolated desktop launch. Exercise prepared content, then close normally (10 minute limit). Private profile:',env['HAZEL_DATA'],flush=True)
    else:print('AUTOMATED PRODUCT:',name,'— source/SDK denied; real frames and guarded normal close',flush=True)
    if not interactive:
        # Reject unattended launches before application construction if private
        # storage was omitted. Never fall back to the owner's normal profile.
        unsafe=env.copy();unsafe.pop('HAZEL_DATA')
        result=subprocess.run(isolation_command([bundle/'Contents/MacOS'/name,'--smoke-test',*backend],source_sdk,metal),
                              cwd=working,env=unsafe,capture_output=True,text=True,timeout=20)
        rejection=result.stdout+result.stderr
        (logs/(name+'-'+mode+'Guard.log')).write_text(rejection,encoding='utf-8')
        if result.returncode!=1 or '--smoke-test requires absolute HAZEL_DATA and HAZEL_SAVE_ROOT' not in rejection or 'Creating window' in rejection:
            raise RuntimeError('Product did not reject missing private smoke-test storage before window creation')
    with log.open('w',encoding='utf-8') as stream:
        command=[bundle/'Contents/MacOS'/name,*([] if interactive else ['--smoke-test']),*backend]
        process=subprocess.Popen(isolation_command(command,source_sdk,metal),cwd=working,env=env,stdout=stream,stderr=subprocess.STDOUT)
        print('OWNED PRODUCT PID:',process.pid,'LOG:',log,flush=True)
        images=set();deadline=time.monotonic()+(600 if interactive else 120)
        try:
            # Read the owned process's mapped native files without debugger
            # entitlements or dyld environment flags. Shared-cache OS images
            # need not have individual vnode mappings; packaged dylibs do.
            while process.poll() is None:
                if time.monotonic()>=deadline:raise RuntimeError(mode+' product acceptance timed out; no normal-close pass was recorded')
                mapped=subprocess.run(['/usr/sbin/lsof','-a','-p',str(process.pid),'-d','txt','-Fn'],capture_output=True,text=True,timeout=5)
                if mapped.returncode and process.poll() is None:
                    # A completed teardown can drop txt mappings just before
                    # waitpid observes exit. Earlier positive mappings and all
                    # final lifecycle/closure/signature gates remain mandatory.
                    completed=not interactive and images and 'SMOKE PASS: application teardown completed' in log.read_text(errors='replace')
                    if not completed:raise RuntimeError('Cannot inspect owned product native mappings: '+mapped.stderr)
                for line in mapped.stdout.splitlines():
                    if line.startswith('n') and (line.endswith('.dylib') or '/Contents/MacOS/' in line):images.add(line[1:])
                time.sleep(.1)
            status=process.returncode
        finally:
            if process.poll() is None:process.kill();process.wait()
            # Retain useful diagnostics even on timeout; this is evidence of
            # an attempted launch, never a normal-shutdown acceptance marker.
            (logs/(name+'-'+mode+'-NativeMappings.log')).write_text('\n'.join(sorted(images))+'\n')
    text=log.read_text(errors='replace')
    if status or name+' ready:' not in text or 'Terminating GLFW' not in text:
        raise RuntimeError(mode+' product did not start/close normally: '+str(log)+'\n'+text)
    if not interactive and ('SMOKE: 60 rendered frames' not in text or 'SMOKE PASS: application teardown completed' not in text):
        raise RuntimeError('Product did not prove rendered frames and completed teardown: '+str(log))
    if (automatic or (default and metal)) and 'active Metal 4 (selected before window initialization)' not in text:
        raise RuntimeError('Packaged Automatic did not resolve native Metal before window initialization: '+str(log))
    if default and not metal and 'active OpenGL (selected before window initialization)' not in text:
        raise RuntimeError('Packaged default ignored the saved OpenGL request: '+str(log))
    if metal:
        from macos.metal_m5 import native_result
        native_result(text,imgui=name=='Hazelnut')
    contents = bundle/'Contents'
    shipped=[*contents.joinpath('MacOS').iterdir(), *((contents/'Resources/Scripts/dotnet').rglob('*.dylib'))]
    identities={(p.stat().st_dev,p.stat().st_ino) for p in shipped}
    invalid=[]
    for path in images:
        if path.startswith(('/System/Library/','/usr/lib/','/Library/Apple/System/',
                            '/System/Volumes/Preboot/Cryptexes/OS/System/Library/',
                            '/System/Volumes/Preboot/Cryptexes/OS/usr/lib/')):continue
        info=Path(path).stat()
        if (info.st_dev,info.st_ino) not in identities:invalid.append(path)
    if invalid:
        raise RuntimeError(mode+' product native closure failed: '+str(log)+'; unexpected images: '+str(invalid))
    hz.run(['codesign','--verify','--deep','--strict',bundle])
    print('PASS:',name,mode,'actual relocated product startup/normal shutdown, runtime-loaded closure and unchanged signature; human interaction details remain separately recorded',flush=True)


def missing_editor_shader(bundle,working,logs,source_sdk):
    # Run only after pristine acceptance; restore the exact sealed resource even
    # on failure. This tests the new library's failure path, not a signed product.
    library=bundle/'Contents/Resources/shaders/metal/ImGui.metallib'
    saved=library.with_suffix('.absent')
    env={key:value for key,value in os.environ.items() if not key.startswith(('HAZEL_','DYLD_','MTL_'))}
    env.update(PATH='/usr/bin:/bin',DEVELOPER_DIR='/nonexistent',HAZEL_DATA=str(working/'missing-shader-profile'),
               HAZEL_SAVE_ROOT=str(working/'missing-shader-saves'),HAZEL_METAL_TRACE='1')
    library.rename(saved)
    try:
        result=subprocess.run(isolation_command([bundle/'Contents/MacOS/Hazelnut','--metal','--smoke-test'],source_sdk,metal=True),
                              cwd=working,env=env,capture_output=True,text=True,timeout=30)
        text=result.stdout+result.stderr
        (logs/'Hazelnut-MissingImGuiShader.log').write_text(text)
        if result.returncode!=1 or 'ImGui Metal 4 pipeline creation failed' not in text or 'SMOKE PASS:' in text:
            raise RuntimeError('Missing editor shader did not fail cleanly without runtime source compilation')
        if 'live_attachment_generations=0 pending_bytes=0' not in text:
            raise RuntimeError('Missing editor shader did not retire native resources')
    finally:
        saved.rename(library)
    hz.run(['codesign','--verify','--deep','--strict',bundle])
    print('PASS: missing offline ImGui library rejects cleanly and restores the signed package',flush=True)


def packages(output,profile,interactive=False,interactive_app=None,logs=None):
    native_profile(profile)
    hz.macos_toolchain()
    sdk=hz.dotnet.sdk_path(hz.ROOT)
    from internal.package_tests import extract_verified
    from macos.packaging import audit_binary, runtime_binaries, sign
    logs=logs or hz.ROOT/'build/testing/packages/macos';logs.mkdir(parents=True,exist_ok=True)
    # Preserve each desktop attempt, including failures, without overwriting a
    # previous app's diagnostics when qualifying the products separately.
    desktop_logs=Path(tempfile.mkdtemp(prefix='desktop-',dir=logs)) if interactive else None
    if interactive_app:
        other='Nutella' if interactive_app=='Hazelnut' else 'Hazelnut'
        print('NOT EXECUTED:',other,'desktop acceptance; only',interactive_app,'was selected',flush=True)
    with tempfile.TemporaryDirectory(prefix='Hazel relocated ü space ') as folder:
        working=Path(folder)
        # Prove the restriction before accepting any package evidence.
        denied=subprocess.run(isolation_command(['/bin/cat',hz.ROOT/'premake5.lua'],sdk),capture_output=True)
        if denied.returncode==0:raise RuntimeError('Package test isolation did not deny source SDK access')
        for command in (['/usr/bin/xcrun','--version'], ['/bin/cat',hz.ROOT/'Hazel/Resources/shaders/ImGui.metal']):
            denied=subprocess.run(isolation_command(command,sdk,metal=True),capture_output=True)
            if denied.returncode==0:raise RuntimeError('Metal package isolation did not deny developer compiler/source access')
        (logs/'isolation.txt').write_text('PASS: source SDK, developer xcrun and external Metal-source reads denied before product launches\n')
        # Expanded maintained probes require the same frozen fixture projects
        # as the normal suite. These test-only inputs are outside pristine bundles.
        reference=snapshot('RenderingReference',working/'probe-fixtures/reference','RenderingReference.hproj')
        showcase=snapshot_studio(working/'probe-fixtures/showcase')
        for name in ('Hazelnut','Nutella'):
            cwd=working/name/'unrelated cwd';cwd.mkdir(parents=True)
            root=extract_verified(output/f'{name}-macos-arm64-Release.zip',working)
            bundle=root/(name+'.app');contents=bundle/'Contents';native=contents/'MacOS'
            scripts=contents/'Resources/Scripts'
            hz.run(['codesign','--verify','--deep','--strict',bundle])
            for binary in [*native.iterdir(), *runtime_binaries(scripts/'dotnet')]:
                audit_binary(binary, native if binary.parent == native else scripts/'dotnet')
            for metal in (False,True):
                product_acceptance(name,bundle,cwd,logs,sdk,metal=metal)
            product_acceptance(name,bundle,cwd,logs,sdk,metal=True,automatic=True)
            from internal.packaging import load_project
            _,config,_=load_project(next((contents/'Resources/Project').glob('*.hproj')))
            default_metal=config.get('Rendering',{}).get('Backend','Automatic')!='OpenGL'
            product_acceptance(name,bundle,cwd,logs,sdk,metal=default_metal,default=True)
            if name=='Hazelnut':missing_editor_shader(bundle,cwd,logs,sdk)
            if interactive and (interactive_app is None or interactive_app==name):
                product_acceptance(name,bundle,cwd,desktop_logs,sdk,interactive=True)
            env=environment(working/name,contents/'Resources')
            env.update(HAZEL_RENDERING_REFERENCE_PROJECT=str(reference),HAZEL_RENDERING_SHOWCASE_PROJECT=str(showcase))
            if name=='Hazelnut':
                from internal.package_tests import native_import_helper
                source=(hz.ROOT/'examples/RenderingReference/Assets/Reference/Import_v1/Sources/SlotsAndInstances.glb').read_bytes()
                native_import_helper(contents/'MacOS/HazelProject',contents/'Resources',cwd,env,source,
                                     isolation_command([],sdk))
            env['DYLD_PRINT_LIBRARIES']='1'
            hz.copy_tree(contents/'Resources',cwd/'assets')
            hz.copy_tree(hz.ROOT/'tests/fixtures/assets',cwd/'assets')
            hz.copy_tree(hz.ROOT/'tests/fixtures/typography',cwd/'typography')
            if name=='Nutella':
                for args,needle in [(['--help'],'StartScene'),(['--list-projects'],'.hproj')]:
                    result=subprocess.run(isolation_command([contents/'MacOS'/name,*args],sdk),cwd=cwd,env=env,capture_output=True,text=True,timeout=20)
                    if result.returncode or needle not in result.stdout:raise RuntimeError('Relocated runtime CLI failed: '+result.stderr)
            # Copies of maintained native regression executables consume exactly
            # the extracted runtime/resources. Original bundle signatures above
            # are checked before adding test-only probes to this disposable copy.
            for test in ('MigrationRenderer2DSmoke','MigrationCoralSmoke','MigrationRuntimeSessionSmoke'):
                probe=contents/'MacOS'/test;hz.copy_changed(hz.binaries('Release')/test/test,probe)
                sign(probe)
                args=[probe]
                if test != 'MigrationRenderer2DSmoke':
                    args += [contents/'Resources/Scripts/Hazel-ScriptCore.dll',hz.binaries('Release')/'MigrationManagedFixture/MigrationManagedFixture.dll']
                    fixture=contents/'Resources/Scripts/Regression.dll';hz.copy_changed(args[-1],fixture);args[-1]=fixture
                text=logged(isolation_command(args,sdk),cwd,env,logs/(name+'-'+test+'.log'))
                loads=[line for line in text.splitlines() if line.startswith(('dyld[','LOADED_IMAGE '))]
                forbidden=[line for line in loads if str(hz.ROOT) in line or '/opt/homebrew/' in line or '/Cellar/' in line]
                if forbidden or (test != 'MigrationRenderer2DSmoke' and not any(
                        str(scripts/'dotnet') in line and 'libcoreclr.dylib' in line for line in loads)):
                    raise RuntimeError('Relocated dynamic closure failed: '+str(forbidden))
            print('PASS:',name,'extracted signature/checksums, arm64/static closure, denied-source Apple rendering/picking and managed RuntimeSession lifecycle',flush=True)
    if not interactive:print('MANUAL ACCEPTANCE: --interactive adds physical dialogs/input/window checks; automated product frames do not establish those interactions',flush=True)
