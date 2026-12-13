"""Verify extracted application archives with source/SDK roots unavailable."""
import contextlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import zipfile
import hazel as hz
from internal.testing.desktop import Desktop
from internal.tests import software_driver
from internal.dotnet import file_hash


def wait_for(process,condition,message,timeout=90):
    deadline=time.monotonic()+timeout
    while time.monotonic()<deadline:
        if process.poll() is not None:raise RuntimeError(message+f'; process exited {process.returncode}')
        value=condition()
        if value:return value
        time.sleep(.1)
    raise RuntimeError(message)


def player_title(project):
    import yaml
    config = yaml.load(project.read_text(encoding='utf-8'), Loader=yaml.BaseLoader)['Project']
    return config.get('Application', {}).get('DisplayName') or config['Name']


def cli(executable,working,env):
    headless=env.copy();headless.pop('DISPLAY',None)
    def invoke(args,success,needle=None):
        result=subprocess.run([str(executable),*args],cwd=working,env=headless,text=True,encoding='utf-8',capture_output=True,timeout=20)
        text=result.stdout+result.stderr
        if (result.returncode==0)!=success or (needle and needle not in text):raise RuntimeError('CLI contract failed: '+str(args)+'\n'+text)
        if 'Creating window' in text:raise RuntimeError('CLI validation initialized graphics')
        return text
    invoke(['--help'],True,'StartScene');invoke(['--list-projects'],True,'.hproj')
    invoke(['--fps-limit'],False,'Use --fps-limit 30')
    invoke(['--fps-limit','60'],False,'Use --fps-limit 30')
    invoke(['--fps-limit','30','--fps-limit','30'],False,'Use --fps-limit 30')
    invoke(['--fps-limit','30','--opengl'],False,'requires the Metal player')
    for args in (['--unknown'],['--project'],['--project','--help'],['--help','--list-projects'],['--project','missing.hproj'],['--help','--help'],['--list-projects','--list-projects'],['--project','one.hproj','--project','two.hproj'],['unexpected.hproj']):invoke(args,False)
    root=executable.parent;original=next(root.glob('*.hproj'));saved=original.with_suffix('.saved')
    original.rename(saved)
    try:
        invoke([],False,'No root-level .hproj')
        if invoke(['--list-projects'],True).strip():raise RuntimeError('Empty discovery returned a candidate')
    finally:saved.rename(original)
    other=root/'AAA-é.hproj';shutil.copyfile(original,other)
    try:
        candidates=invoke(['--list-projects'],True).splitlines()
        if candidates!=sorted(candidates):raise RuntimeError('Project discovery order is not deterministic')
        invoke([],False,'Multiple projects')
    finally:other.unlink()
    # Explicit relative paths resolve in the invocation directory, before graphics.
    relative=working/'relative-invalid.hproj';relative.write_text('invalid descriptor',encoding='utf-8')
    try:
        text=invoke(['--project',relative.name],False,'Cannot parse/open')
        if relative.as_posix() not in text.replace('\\','/'):
            raise RuntimeError('Relative CLI project did not resolve against invocation directory')
    finally:relative.unlink()
    nested=root/'nested candidates';nested.mkdir()
    try:
        shutil.copyfile(original,nested/'Nested.hproj')
        if invoke(['--list-projects'],True).splitlines()!=[original.name]:raise RuntimeError('Discovery searched below package root')
    finally:shutil.rmtree(nested)


@contextlib.contextmanager
def unavailable_sources():
    # Rename only task-owned resource/SDK roots, always restoring in finally. The
    # canonical build lock excludes builds and VS Code tasks during this check.
    roots=[hz.ROOT/'Hazel/Resources',hz.ROOT/'Hazelnut/Resources',hz.ROOT/'examples',
           hz.ROOT/'build/dependencies/dotnet',hz.ROOT/'build/dependencies/coral']
    moved=[]
    try:
        for root in roots:
            if root.exists():
                hidden=root.with_name(root.name+'.package-test-hidden')
                if hidden.exists():raise RuntimeError('Preserve unexpected package-test backup: '+str(hidden))
                root.rename(hidden);moved.append((root,hidden))
        yield
    finally:
        for root,hidden in reversed(moved):hidden.rename(root)


def extract_verified(archive,working):
    checksum=archive.with_name(archive.name+'.sha256').read_text().split()[0]
    if file_hash(archive, 'sha256')!=checksum:raise RuntimeError('Archive checksum mismatch')
    if archive.suffix=='.zip':
        with zipfile.ZipFile(archive) as zipped:
            zipped.extractall(working)
            for member in zipped.infolist():
                mode=(member.external_attr>>16)&0o777
                if mode: (working/member.filename).chmod(mode)
    else:shutil.unpack_archive(archive,working)
    suffix='.zip' if archive.name.endswith('.zip') else '.tar.gz'
    path=working/archive.name.removesuffix(suffix)
    for line in (path/'SHA256SUMS').read_text().splitlines():
        digest,relative=line.split('  ',1)
        if file_hash(path/relative, 'sha256')!=digest:raise RuntimeError('Extracted file checksum mismatch: '+relative)
    if any(p.is_symlink() for p in path.rglob('*')):raise RuntimeError('Archive contains runtime symlinks')
    return path



def native_import_helper(executable,resources,working,env,source,command_prefix=()):
    """Exercise the shipped producer from an unrelated cwd without an SDK."""
    private=working/'Native import ü';private.mkdir()
    fixture=private/'fixture.glb';fixture.write_bytes(source)
    def run(arguments):
        result=subprocess.run([*command_prefix,str(executable),*map(str,arguments)],cwd=working,env=env,
                              capture_output=True,timeout=60)
        # Keep even a platform-library error's original bytes reviewable. A
        # decode failure must not discard stderr or hide the producer failure.
        stdout=result.stdout.decode('utf-8',errors='backslashreplace')
        stderr=result.stderr.decode('utf-8',errors='backslashreplace')
        if result.returncode:raise RuntimeError('Relocated native import failed: '+stdout+stderr)
        if 'Creating window' in stdout+stderr:raise RuntimeError('Native producer initialized a GPU')
        return stdout.strip()
    if run(['--import-contract'])!='HAZEL_ASSET_IMPORT_CONTRACT=1':raise RuntimeError('Shipped native importer contract mismatch')
    project=private/'Project'
    run(['create','--name','Relocated native import','--identifier','RelocatedImport','--destination',project,
         '--templates',resources/'Templates'])
    descriptor=project/'RelocatedImport.hproj'
    run(['import-glb',descriptor,fixture,'Imported/Diagnostic'])
    manifest=project/'Assets/Imported/Diagnostic/Import.himport'
    if not manifest.is_file() or not list(project.rglob('*.hgeom')) or not list(project.rglob('*.hmat')):
        raise RuntimeError('Shipped producer omitted native assets')
    accepted=manifest.read_bytes()
    run(['reimport-glb',descriptor,'Imported/Diagnostic/Import.himport'])
    if manifest.read_bytes()!=accepted:raise RuntimeError('Unchanged relocated reimport rewrote accepted generation')
    if list(project.rglob('*.dll')):raise RuntimeError('Native asset authoring compiled an unused script stub')
    print('PASS: relocated native helper create/import/unchanged reimport, native artifacts, no GPU or script compilation',flush=True)


def graphics_environment(profile):
    env={key:value for key,value in os.environ.items() if not key.upper().startswith(('DOTNET_', 'COREHOST_'))}
    for key in ('HAZEL_RESOURCES','LD_LIBRARY_PATH','LD_PRELOAD','MESA_GL_VERSION_OVERRIDE','MESA_GLSL_VERSION_OVERRIDE','LIBGL_ALWAYS_SOFTWARE','GALLIUM_DRIVER','LP_NUM_THREADS'):env.pop(key,None)
    if profile in ('software','gl41'):env.update(LIBGL_ALWAYS_SOFTWARE='1',GALLIUM_DRIVER='llvmpipe',LP_NUM_THREADS='2')
    if profile=='gl41':env.update(MESA_GL_VERSION_OVERRIDE='4.1',MESA_GLSL_VERSION_OVERRIDE='410')
    return env

def package_tests(output,profile='native',interactive=False,interactive_app=None):
    if profile!='gl41' and not interactive:
        from internal.packaging_checks import content_only_contracts
        content_only_contracts(profile)
    if hz.SYSTEM=='macos':
        from macos.qualification import packages
        return packages(output,profile,interactive,interactive_app)
    if interactive:raise RuntimeError('--interactive is the macOS product acceptance path; Windows/Linux use their maintained desktop harness')
    hz.yaml_tools()
    suffix='.zip' if hz.SYSTEM=='windows' else '.tar.gz'
    archives=[output/f'{name}-{hz.SYSTEM}-x86_64-Release{suffix}' for name in ('Nutella','Hazelnut')]
    logs=hz.ROOT/'build/testing/packages';logs.mkdir(parents=True,exist_ok=True)
    driver=software_driver() if hz.SYSTEM=='windows' and profile!='native' else None
    with tempfile.TemporaryDirectory(prefix='Hazel extraction space-é-🚀 ') as temp:
        working=Path(temp);unrelated=working/'unrelated cwd';unrelated.mkdir()
        packages=[]
        for archive in archives:
            path=extract_verified(archive,working)
            if driver:
                for dll in driver.glob('*.dll'):hz.copy_changed(dll,path/dll.name)
            packages.append(path)
        env=graphics_environment(profile)
        import_source=(hz.ROOT/'examples/RenderingReference/Assets/Reference/Import_v1/Sources/SlotsAndInstances.glb').read_bytes()
        desktop=Desktop()
        try:
            with unavailable_sources():
                for path in packages:
                    name=path.name.split('-')[0];executable=path/(name+('.exe' if hz.SYSTEM=='windows' else ''))
                    env['HAZEL_DATA']=str(working/'data'/name)
                    if name=='Nutella':cli(executable,unrelated,env)
                    else:native_import_helper(path/('HazelProject'+hz.EXECUTABLE_SUFFIX),path/'Resources',working,env,import_source)
                    log=logs/(name+'-'+profile+'.log')
                    with log.open('w',encoding='utf-8') as stream:
                        process=subprocess.Popen([str(executable)],cwd=unrelated,env=env,stdout=stream,stderr=subprocess.STDOUT)
                        try:
                            title = player_title(next(path.glob('*.hproj'))) if name == 'Nutella' else name
                            window=wait_for(process,lambda:desktop.find(process.pid,title),name+' did not create a native window')
                            desktop.resize(window,960,640)
                            wait_for(process,lambda:desktop.geometry(window)[2:]==(960,640),name+' did not apply resize',20)
                            wait_for(process,lambda:name+' ready:' in log.read_text(errors='replace'),name+' did not finish packaged startup')
                            time.sleep(2);desktop.activate(window)
                            if hz.SYSTEM=='linux':
                                maps=Path('/proc')/str(process.pid)/'maps'
                                text=maps.read_text()
                                if str(hz.ROOT) in text:raise RuntimeError('Extracted application loaded a native library from the source checkout')
                                if 'libcoreclr.so' not in text or not any(str(path/'Resources/Scripts/dotnet') in line
                                                                        for line in text.splitlines() if 'libcoreclr.so' in line):
                                    raise RuntimeError('Extracted application did not load its private CoreCLR')
                            # Rendering/lifecycle smoke, independent of dock coordinates/art.
                            # Runtime transitions and gameplay outcomes are asserted directly
                            # by RuntimeSessionSmoke, EditorSmoke and ExampleGamesSmoke.
                            def painted():
                                width,height,pixels=desktop.capture(window)
                                stride=max(1,width*height//2048)*3
                                return len({pixels[i:i+3] for i in range(0,len(pixels)-2,stride)})>1
                            wait_for(process,painted,name+' did not present a nonblank frame',20)
                            desktop.resize(window,900,640)
                            wait_for(process,lambda:desktop.geometry(window)[2:]==(900,640) and painted(),name+' resize did not present',20)
                            desktop.close(window)
                            if process.wait(timeout=30)!=0:raise RuntimeError(name+' failed shutdown')
                        finally:
                            if process.poll() is None:process.kill();process.wait()
                    text=log.read_text(errors='replace')
                    if '[error]' in text.lower() or '[critical]' in text.lower() or 'Failed to' in text:raise RuntimeError('Packaged runtime failure:\n'+text)
                    if profile in ('software','gl41') and 'llvmpipe' not in text.lower():raise RuntimeError('Packaged test did not use isolated software graphics')
                    if any(unrelated.glob('HazelProfile*.json')):raise RuntimeError('Release execution produced profiling dumps')
                    print('PASS: extracted '+name+', unrelated cwd, spaces/Unicode, startup/render/resize/graceful close; source assets/SDK unavailable',flush=True)
        finally:desktop.shutdown()
