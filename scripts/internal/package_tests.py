"""Verify extracted application archives with source/SDK roots unavailable."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import zipfile
import hazel as hz
from internal.dotnet import file_hash


def cli(executable, working, env, project_root, command_prefix=()):
    headless=env.copy();headless.pop('DISPLAY',None)
    def invoke(args,success,needle=None):
        result=subprocess.run([*command_prefix,str(executable),*args],cwd=working,env=headless,text=True,encoding='utf-8',capture_output=True,timeout=20)
        text=result.stdout+result.stderr
        if (result.returncode==0)!=success or (needle and needle not in text):raise RuntimeError('CLI contract failed: '+str(args)+'\n'+text)
        if 'Creating window' in text:raise RuntimeError('CLI validation initialized graphics')
        return text
    invoke(['--help'],True,'StartScene');invoke(['--list-projects'],True,'.hproj')
    invoke(['--metal','--automatic'],False,'backend override')
    invoke(['--opengl'],False,'retired')
    invoke(['--fps-limit'],False,'Use --fps-limit 30')
    invoke(['--fps-limit','60'],False,'Use --fps-limit 30')
    invoke(['--fps-limit','30','--fps-limit','30'],False,'Use --fps-limit 30')
    for args in (['--unknown'],['--project'],['--project','--help'],['--help','--list-projects'],['--project','missing.hproj'],['--help','--help'],['--list-projects','--list-projects'],['--project','one.hproj','--project','two.hproj'],['unexpected.hproj']):invoke(args,False)
    root=project_root;original=next(root.glob('*.hproj'));saved=original.with_suffix('.saved')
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


def graphics_environment():
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith(('DOTNET_', 'COREHOST_'))}
    for key in ('HAZEL_RESOURCES', 'LD_LIBRARY_PATH', 'LD_PRELOAD'):
        env.pop(key, None)
    return env


def package_tests(output, profile='native', interactive=False, interactive_app=None):
    if interactive and hz.SYSTEM != 'macos':
        raise RuntimeError('Interactive package tests require Apple Silicon macOS with Metal 4')
    if not interactive:
        from internal.packaging_checks import content_only_contracts
        content_only_contracts()
    if hz.SYSTEM == 'macos':
        from macos.qualification import packages
        return packages(output, profile, interactive, interactive_app)
    print('Package content checks completed. Graphics are temporarily unavailable on this platform.')
