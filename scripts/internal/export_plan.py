"""Build Settings v1. Only the reviewed projection may cross into a game."""
from collections import defaultdict
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile
import time
import xml.etree.ElementTree as ET

import hazel as hz
from internal.authoring import native_environment, stage, tools_ready, validate_build_tools
from internal.dotnet import file_hash
from internal.export_archive import inventory, validate_names, write_verified_archive
from internal.metal_delivery import verify_packaged
from internal.managed_tools import PROJECT_FILE, runtime_scripts, sdk_root
from internal.packaging import authored_files, load_project, validate_export_renderer, validate_project

CONTENTS = 'Nutella.app/Contents/'
RESOURCES = CONTENTS + 'Resources/'
PROJECT = RESOURCES + 'Project/'
TRANSFORMS = {
    CONTENTS + 'MacOS/Nutella': 'Local ad-hoc signature',
    CONTENTS + '_CodeSignature/CodeResources': 'Local ad-hoc resource seal',
    CONTENTS + 'Info.plist': 'Application identity',
    RESOURCES + 'Application.icns': 'Application icon',
    RESOURCES + 'build.json': 'Runtime and project identity',
}
# Only these types can become *new roots*. A native reader can require other
# data, e.g. a particular cooked generation, without making it user-selectable.
DYNAMIC = set('.hazel .hprefab .hsprites .hsgraph .hanim .hfont .hstyle .hmesh .hmat .himport .henv .hcam '
              '.png .jpeg .jpg .tga .bmp .ttf .otf .wav .ogg .json .csv .txt .bin'.split())
PROTECTED = set('.cs .csproj .dll .exe .lua .glb .gltf .fbx .save .key .pem .p12 .env .pdb .mdb '
                '.sln .dylib .sh .py .log .tmp .bak .user .private-note .hproj .lock'.split())


def canonical(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(',', ':')).encode('utf-8')


def identity(value):
    return hashlib.sha256(canonical(value)).hexdigest()


def attribution(name):
    return bool(re.fullmatch(r'(?i)(license|licence|copying|copyright|notices?|credits|ofl|thirdpartynotices)(\.(txt|md))?', name))


def blocked(path):
    return (any(p.startswith('.') or p.casefold() in
                {'obj', 'bin', 'bin-int', 'intermediates', 'saves', 'tools', 'editor', 'cache', 'temp', 'private'}
                for p in path.parts) or path.suffix.lower() in PROTECTED or
            re.search(r'(?i)(credential|password|secret|private[._-]?key|token|\.build\.json$)', path.name))


def producer_owned(path):
    return any(part.casefold() in ('generations', 'source', 'prepared') or part.casefold().endswith('.prepared')
               for part in path.parts)


def candidate(path):
    return not blocked(path) and path.suffix in DYNAMIC and not producer_owned(path)


def real(path):
    """Reject aliases below the selected root, including links to other owned files."""
    if not stat.S_ISREG(path.lstat().st_mode) or path.resolve() != path or path.stat().st_mode & 0o7000:
        raise RuntimeError('Expected an unlinked regular file: ' + str(path))
    return path


def attributes(path):
    info = real(path).stat()
    return dict(size=info.st_size, sha256=file_hash(path, 'sha256'), mode=stat.S_IMODE(info.st_mode))


def members(assets):
    if (assets/'.hazel-relocation').exists():
        raise RuntimeError('Open the project to finish asset relocation before export')
    paths = {}
    pending = [assets]
    while pending:
        for path in pending.pop().iterdir():
            kind = path.lstat().st_mode
            if stat.S_ISDIR(kind):
                pending.append(path)
            elif stat.S_ISREG(kind):
                paths[path.relative_to(assets).as_posix()] = path
            else:
                raise RuntimeError('Remove link or special file from Assets: ' + str(path))
    return paths


def native_closure(descriptor, assets, roots):
    validate_names(roots)
    tool = hz.binaries('Release')/'SpriteAssetAudit'/('SpriteAssetAudit'+hz.EXECUTABLE_SUFFIX)
    with tempfile.TemporaryDirectory(prefix='hazel-roots-') as scratch:
        request, response = Path(scratch)/'roots', Path(scratch)/'closure.json'
        request.write_text(''.join(name+'\n' for name in sorted(roots)), encoding='utf-8')
        env = native_environment()
        env['HAZEL_RESOURCES'] = str(runtime_scripts('Release').parent if hz.INSTALLED else hz.ROOT/'Hazel/Resources')
        audit = subprocess.run([tool, assets, request, '--project', descriptor, '--closure', response],
                               env=env, capture_output=True, text=True, encoding='utf-8', timeout=300)
        if audit.returncode or not response.is_file():
            raise RuntimeError(audit.stderr.strip() or 'Rebuild matching Release SpriteAssetAudit')
        report = json.loads(response.read_bytes())
        if report.get('version') != 1 or set(report['dependencies']) != set(roots) | {'$project'}:
            raise RuntimeError('Mismatched native closure. Rebuild matching tools.')
        return report


@dataclass
class Selection:
    descriptor: Path
    config: dict
    assets: Path
    reasons: dict
    scripts: set
    build: list
    module: str
    excluded: list


def script_references(recipe):
    """Bind only the offline Hazel recipe. No custom targets or outside compiler inputs."""
    try:
        root = ET.parse(recipe).getroot()
    except ET.ParseError as error:
        raise RuntimeError('Fix the script project file: '+str(error)) from error
    message = ('Building scripts requires the offline HazelScripts.csproj recipe with Source/**/*.cs '
               'and project-owned sibling references. Remove custom build steps or external inputs.')
    if root.tag != 'Project' or root.attrib != {'Sdk': 'Microsoft.NET.Sdk'}:
        raise RuntimeError(message)
    for group in root:
        if group.tag not in ('PropertyGroup', 'ItemGroup') or group.attrib:
            raise RuntimeError(message)
        for item in group:
            if group.tag == 'PropertyGroup':
                if (item.tag not in ('TargetFramework', 'EnableDefaultCompileItems', 'AssemblyName')
                        or item.attrib or len(item) or not re.fullmatch(r'[a-zA-Z0-9_.-]+', item.text or '')):
                    raise RuntimeError(message)
            elif item.tag == 'Compile' and item.attrib == {'Include': 'Source/**/*.cs'} and not len(item):
                continue
            elif (item.tag == 'Reference' and set(item.attrib) == {'Include'} and
                  re.fullmatch(r'[a-zA-Z0-9_.-]+', item.get('Include')) and len(item.findall('HintPath')) == 1):
                for field in item:
                    if field.attrib or len(field) or field.tag not in ('Private', 'HintPath'):
                        raise RuntimeError(message)
                    if field.tag == 'Private' and field.text not in ('true', 'false'):
                        raise RuntimeError(message)
                    if field.tag == 'HintPath' and field.text != '$(HazelScriptCore)':
                        hint = (field.text or '').strip().replace('\\', '/')
                        if not re.fullmatch(r'[a-zA-Z0-9_./-]+', hint):
                            raise RuntimeError(message)
                        yield hint
            else:
                raise RuntimeError(message)


def project_selection(descriptor, include=(), exclude=()):
    if descriptor.is_symlink() or not descriptor.is_file():
        raise RuntimeError('Choose the original project descriptor')
    descriptor, config, assets = load_project(descriptor, 'Release')
    validate_export_renderer(config)
    base = descriptor.parent
    prefix = config['AssetDirectory'].replace('\\', '/')
    validate_names([prefix])
    if base/prefix != assets:
        raise RuntimeError('AssetDirectory must be a real directory inside the project')
    available = members(assets)
    decisions = set(include) | set(exclude)
    validate_names(sorted(decisions))
    if set(include) & set(exclude):
        raise RuntimeError('Resolve conflicting Include and Exclude choices')
    reasons = defaultdict(set)
    reasons[descriptor.name].add('Saved project descriptor')
    roots = {config['StartScene'].replace('\\', '/'): 'Startup scene'}
    if 'CameraTour' in config:
        roots[config['CameraTour'].replace('\\', '/')] = 'Camera tour'
    for name in sorted(decisions):
        path = Path(name)
        if not path.is_relative_to(prefix) or not candidate(path.relative_to(prefix)):
            raise RuntimeError('Protected or unsupported choice. Remove from Build Settings: '+name)
        rel = path.relative_to(prefix).as_posix()
        if name in include:
            if rel not in available:
                raise RuntimeError('Restore the exact file or remove the extra: '+name)
            roots.setdefault(rel, 'Explicit dynamic content')
    for root in roots:
        validate_names([root])
        if root not in available or blocked(Path(root)):
            raise RuntimeError('Required file is missing, protected or incorrectly cased: '+root)
    report = native_closure(descriptor, assets, roots)
    for root, dependencies in report['dependencies'].items():
        if root in roots:
            reasons[prefix+'/'+root].add(roots[root])
        for child in dependencies:
            validate_names([child])
            if blocked(Path(child)) or child not in available:
                raise RuntimeError(f'{root} requires protected, missing or incorrectly cased asset {child}')
            reasons[prefix+'/'+child].add('Application artwork' if root == '$project' else 'Required by '+root)
    scripts = {item for group in report['scripts'].values() for item in group}
    module = prefix+'/'+config['ScriptModulePath'].replace('\\', '/')
    validate_names([module])
    if Path(module).name.casefold() == 'hazel-scriptcore.dll':
        raise RuntimeError('ScriptModulePath must not replace ScriptCore')
    build = []
    if scripts:
        build = sorted(prefix+'/'+rel for rel in available
                       if rel == 'Scripts/'+PROJECT_FILE or
                       (rel.startswith('Scripts/Source/') and rel.endswith('.cs') and
                        not any(part.startswith('.') or part.casefold() in ('obj', 'intermediates', 'bin', 'bin-int')
                                for part in Path(rel).parts)))
        if not any(path.endswith('.cs') for path in build):
            if not (base/module).is_file():
                raise RuntimeError('Assigned scripts require saved C# sources or a compiled module: '+module)
            build.clear()
            reasons[module].add('Compiled script module for '+', '.join(sorted(scripts)))
        recipe = assets/'Scripts'/PROJECT_FILE
        if recipe.is_file():
            # Hazel's offline recipe can bind a sibling via an explicit HintPath.
            # Only PackageAudit can establish that the module actually needs it.
            for hint in script_references(recipe):
                validate_names([hint])
                sibling = prefix+'/Scripts/'+hint
                if (not hint.endswith('.dll') or Path(sibling).parent != Path(module).parent
                        or sibling == module or not (base/sibling).is_file()):
                    raise RuntimeError('Provide a referenced DLL beside the game module: '+hint)
                reasons[sibling].add('Script reference from '+PROJECT_FILE)
    excluded = []
    for path in sorted(base.iterdir()):
        if attribution(path.name):
            real(path)
            reasons[path.name].add('Project attribution')
        elif path.name.lower() == 'readme.md':
            excluded.append(dict(source=path.name, reason='Legacy project README', ambiguous=False))
    # Retain notices accompanying a required generation, never those from unrelated
    # producer directories. Derive this set before attribution can expand the selection.
    required_dirs = {parent for name in reasons for parent in Path(name).parents}
    for rel, path in sorted(available.items()):
        name = prefix+'/'+rel
        if (attribution(path.name) and not blocked(Path(rel)) and
                (not producer_owned(Path(rel)) or Path(name).parent in required_dirs)):
            reasons[name].add('Asset attribution')
        if name in reasons:
            continue
        possible = candidate(Path(rel))
        ambiguous = possible and name not in exclude
        reason = ('Possible script load. Include or exclude explicitly.' if ambiguous else
                  'Excluded by developer' if possible else
                  'Build input only' if name in build else
                  'Authoring, private or unreferenced data')
        excluded.append(dict(source=name, reason=reason, ambiguous=ambiguous))
    conflict = set(exclude) & reasons.keys()
    if conflict:
        raise RuntimeError('Required files cannot be excluded. Clear exclusion: '+min(conflict))
    validate_names([*reasons, *build])
    return Selection(descriptor, config, assets, reasons, scripts, build, module, excluded)


def tools():
    paths = [hz.binaries('Release')/name/(name+hz.EXECUTABLE_SUFFIX)
             for name in ('SpriteAssetAudit', 'HazelProject')]
    paths += [hz.binaries('Release')/name/(name+'.dll') for name in ('PackageAudit', 'Hazel-ScriptCore')]
    paths += [hz.ROOT/'scripts'/name for name in ('hazel.py', 'internal/export_plan.py',
              'internal/packaging.py', 'internal/branding.py', 'internal/export_archive.py', 'internal/metal_delivery.py',
              'internal/toolchain.json', 'internal/managed_tools.py', 'macos/packaging.py')]
    compiler = sdk_root()/'sdk'/hz.PINS['dotnet']['sdk']
    paths += [sdk_root()/'dotnet', compiler/'MSBuild.dll', compiler/'Roslyn/bincore/csc.dll',
              hz.ROOT/'scripts/internal/dotnet.py', hz.ROOT/'scripts/internal/authoring.py']
    return {p.relative_to(hz.ROOT).as_posix(): attributes(p) for p in paths}


def template_for(work):
    if hz.INSTALLED:
        return hz.ROOT/'Runtime', None
    from internal.branding import check_art
    from macos.packaging import package, shader_generation
    check_art(hz.ROOT)
    # Same producer as package-tooling. No project build or archive on refresh.
    receipt = shader_generation()
    return package('Nutella', None, work, 'NutellaRuntime', template=work/'Runtime', receipt=receipt), receipt


def template_inventory(template):
    entries = inventory(template)
    metadata = json.loads((template/RESOURCES/'build.json').read_bytes())
    verify_packaged(template/RESOURCES/'shaders', metadata.get('metal_shaders'), 'Nutella export template')
    entries.pop('SHA256SUMS', None)
    if hz.INSTALLED:
        listed = {line.split('  ', 1)[1][8:]: line[:64]
                  for line in (hz.ROOT/'TOOL-SHA256SUMS').read_text(encoding='utf-8').splitlines()
                  if line[66:].startswith('Runtime/')}
        listed.pop('SHA256SUMS', None)
        if listed != {k: v['sha256'] for k, v in entries.items()}:
            raise RuntimeError('Player template changed. Reinstall matching authoring tools.')
    missing = TRANSFORMS.keys() - entries.keys()
    if missing or any(name.startswith(PROJECT) for name in entries):
        raise RuntimeError('Incomplete or occupied player template. Rebuild the Release player.')
    core = RESOURCES+'Scripts/Hazel-ScriptCore.dll'
    if entries[core]['sha256'] != file_hash(hz.binaries('Release')/'Hazel-ScriptCore/Hazel-ScriptCore.dll', 'sha256'):
        raise RuntimeError('ScriptCore and player template disagree. Rebuild matching tools.')
    return entries


def choices(path):
    if not os.path.lexists(path):
        return {}
    saved = json.loads(real(path).read_bytes())
    if (not isinstance(saved, dict) or saved.get('version') != 1 or
            not all(isinstance(saved.get(key), list) and all(isinstance(n, str) for n in saved[key])
                    for key in ('include', 'exclude')) or not isinstance(saved.get('baseline'), dict)):
        raise RuntimeError('Unsupported Build Settings. Restore a version 1 selection: '+str(path))
    return saved


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as out:
        tmp = Path(out.name)
        out.write(canonical(data)+b'\n')
    try:
        os.replace(tmp, path)
    finally:
        tmp.unlink(missing_ok=True)


def review_rows(selection, runtime, include):
    files = []
    base = selection.descriptor.parent
    sources = {name: attributes(base/name) for name in sorted(selection.build)}
    for name, reason in sorted(selection.reasons.items()):
        kind = 'extra' if name in include and reason == {'Explicit dynamic content'} else 'required'
        files.append(dict(root='project', source=name, destination=PROJECT+name, kind=kind,
                          reason=' · '.join(sorted(reason)), **attributes(base/name)))
    for name, entry in runtime.items():
        producer = TRANSFORMS.get(name)
        reason = ('Compiled Metal shader' if '/shaders/metal/' in name else
                  'Redistribution notice' if '/licenses/' in name else
                  'Managed runtime' if '/Scripts/' in name else 'Release player template')
        files.append(dict(root='template', source=name, destination=name, reason=producer or reason,
                          kind='generated' if producer else 'runtime', **entry))
    if sources:
        files.append(dict(root='build', source=selection.module, destination=PROJECT+selection.module,
                          kind='generated', reason='Release script build for '+', '.join(sorted(selection.scripts)),
                          sha256='', size=0, mode=0o644))
    files.append(dict(root='build', source='SHA256SUMS', destination='SHA256SUMS', kind='generated',
                      reason='SHA-256 of final signed files', sha256='', size=0, mode=0o644))
    validate_names([row['destination'] for row in files])
    return sorted(files, key=lambda row: row['destination']), sources


def make_review(report, selection, runtime, previous):
    files, sources = review_rows(selection, runtime, report['include'])
    report.update(files=files, excluded=[dict(row) for row in selection.excluded], tools=tools(),
                  inputs=[dict(root='project', source=name, destination=PROJECT+selection.module,
                               reason='Release compiler input only', **info) for name, info in sources.items()])
    ambiguous = [row['source'] for row in selection.excluded if row['ambiguous']]
    if ambiguous:
        report['blockers'].append(f'Choose Include or Exclude for {len(ambiguous)} possible dynamic files, starting with {ambiguous[0]}')
    # Neither diagnostics, presentation order nor the previous review participate.
    report['id'] = identity({k: report[k] for k in ('version', 'target', 'files', 'inputs', 'include', 'exclude', 'tools')})
    old = previous.get('baseline', {})
    if not previous:
        # Compare to the former broad copy, without decoding unrelated documents
        # or trusting an old inventory as an input to the new selection.
        base = selection.descriptor.parent
        legacy = {p.relative_to(base).as_posix() for p in authored_files(selection.assets)
                  if p.suffix.lower() not in ('.cs', '.fbx', '.gltf', '.glb')
                  and not any(part in ('generations', 'source') for part in p.relative_to(selection.assets).parts)}
        legacy.update(p.name for p in base.iterdir() if p.is_file() and
                      (p.name.lower().startswith(('license', 'copying', 'copyright', 'notice')) or p.name == 'README.md'))
        legacy.add(selection.descriptor.name)
        legacy.update(n for n in selection.reasons if 'generations' in Path(n).parts or 'source' in Path(n).parts)
        if selection.build:
            legacy.add(selection.module)
        old = {PROJECT+n: None for n in legacy}
        for item in report['excluded']:
            item['legacy'] = item['source'] in legacy
    baseline = {}
    for row in files:
        dest = row['destination']
        baseline[dest] = identity([row, sources] if dest == PROJECT+selection.module else row)
        if previous:
            row['change'] = ('added' if dest not in old else 'changed' if baseline[dest] != old[dest] else '')
        else:
            row['change'] = 'added' if dest.startswith(PROJECT) and dest not in old else ''
    report['removed'] = sorted(old.keys()-baseline.keys())
    report['saved'] = previous.get('id') == report['id'] and not report['blockers']
    return baseline


def check_current(report, selection, settings, previous, template, runtime):
    def changed(name):
        raise RuntimeError('Export input changed: '+name+'. Refresh Build Settings.')
    if choices(settings) != previous:
        changed(settings.name)
    if tools() != report['tools'] or template_inventory(template) != runtime:
        changed('authoring tools or runtime')
    current = project_selection(selection.descriptor, report['include'], report['exclude'])
    if current != selection:
        changed('asset membership or dependency closure')
    for row in report['files']+report['inputs']:
        if row['root'] == 'project':
            data = attributes(selection.descriptor.parent/row['source'])
            if any(row[key] != value for key, value in data.items()):
                changed(row['source'])


def export_game(project, destination, name, *, review=None, include=(), exclude=(), replace=False,
                save=None, plan_id=None):
    start = time.monotonic()
    if hz.SYSTEM != 'macos' or not hz.TARGET['export_supported']:
        raise RuntimeError('Game exports require the supported native Mac target.')
    if (review and plan_id is not None) or (not review and (include or exclude or save is not None or replace)):
        raise RuntimeError('Use --review FILE to inspect or save decisions before exporting.')
    if plan_id == '' or save == '':
        raise RuntimeError('Supply a reviewed plan ID')
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9_-]*', name):
        raise RuntimeError('Choose a portable package name')
    base = project.parent.resolve(strict=True)
    settings = base/(project.name+'.build.json')
    if review:
        if (review.resolve().is_relative_to(base) or review.is_symlink() or
                review.resolve().is_relative_to(hz.ROOT/'Runtime') or
                (review.exists() and not review.is_file())):
            raise RuntimeError('Keep the local review report outside the project')
        if review.exists():
            try:
                existing = json.loads(review.read_bytes())
                if existing.get('version') != 1 or 'files' not in existing or 'blockers' not in existing:
                    raise ValueError()
            except (ValueError, AttributeError) as error:
                raise RuntimeError('Choose an unused review file') from error
    else:
        destination = output_folder(destination, base)
        original = destination.stat()
        archive = destination/(name+f'-{hz.SYSTEM}-{hz.ARCHITECTURE}-Release.zip')
        if os.path.lexists(archive) or os.path.lexists(str(archive)+'.sha256'):
            raise RuntimeError('Export already exists. Choose another name or folder: '+str(archive))
    previous = choices(settings)
    if review:
        review_target = review.resolve()
    added, dropped = set(include), set(exclude)
    if not replace:
        added.update(set(previous.get('include', ())) - set(exclude))
        dropped.update(set(previous.get('exclude', ())) - set(include))
    report = dict(version=1, id='', target=f'{hz.SYSTEM}-{hz.ARCHITECTURE}-Release',
                  include=sorted(added), exclude=sorted(dropped), excluded=[], files=[], blockers=[],
                  legacy=not previous, removed=[], saved=False)
    with tempfile.TemporaryDirectory(prefix='hazel-review-') as scratch:
        try:
            stage('Resolving saved project dependencies')
            selection = project_selection(project, added, dropped)
            stage('Checking player, scripts, notices and shaders')
            template, receipt = template_for(Path(scratch).resolve())
            runtime = template_inventory(template)
            baseline = make_review(report, selection, runtime, previous)
        except (RuntimeError, OSError, ValueError, subprocess.CalledProcessError) as error:
            if not review or save:
                raise
            report['blockers'].append(str(error))
        print('Plan', report['id'], 'in %.3fs' % (time.monotonic()-start), flush=True)
        if report['blockers'] and (not review or save):
            raise RuntimeError(report['blockers'][0]+'. Use Build Settings or editor-export --review FILE.')
        def recheck():
            if not review and (destination.resolve() != destination or not os.path.samestat(original, destination.lstat())):
                raise RuntimeError('Output directory changed. Retry in a new location.')
            if receipt is not None:
                from macos.packaging import check_stage
                check_stage(receipt, 'Nutella')
            check_current(report, selection, settings, previous, template, runtime)
        if review:
            if review.resolve() != review_target:
                raise RuntimeError('Review destination changed')
            if save:
                if save != report['id']:
                    raise RuntimeError('Inputs changed after review. Refresh before saving.')
                recheck()
                write_json(settings, dict(version=1, id=save, include=report['include'],
                                          exclude=report['exclude'], baseline=baseline))
                report.update(saved=True, legacy=False, removed=[])
                for row in report['files']:
                    row['change'] = ''
            write_json(review, report)
            for message in report['blockers']:
                print('Blocked:', message)
            return
        if (plan_id or previous) and (not report['saved'] or (plan_id and plan_id != report['id'])):
            raise RuntimeError('Review is stale or unsaved. Refresh Build Settings and save the reviewed selection.')
        if selection.build:
            validate_build_tools('Release')
        tools_ready()
        recheck()
        return assemble(selection, report, template, runtime, destination, name, recheck)


def output_folder(path, base):
    target = path.resolve()
    if (target.is_relative_to(base) or target.is_relative_to(hz.ROOT/'Runtime') or
            any(target.is_relative_to(hz.ROOT/p) for p in ('Hazel/Resources', 'bin', 'build/dependencies'))):
        raise RuntimeError('Choose an output outside the source project and player template.')
    if '..' in path.parts or any(p.is_symlink() for p in [path, *path.parents] if str(p) not in ('/tmp', '/var')):
        raise RuntimeError('Choose an output directory without symlinks')
    target.mkdir(parents=True, exist_ok=True)
    if target.resolve() != target:
        raise RuntimeError('Output directory changed')
    return target


def copy_input(base, relative, folder, planned):
    source = real(base/relative)
    destination = folder/relative
    destination.parent.mkdir(parents=True, exist_ok=True)
    with source.open('rb') as src, destination.open('xb') as dst:
        shutil.copyfileobj(src, dst)
    destination.chmod(planned['mode'])
    if any(value != planned[field] for field, value in attributes(destination).items()):
        raise RuntimeError('Input changed while staging '+relative+'. Refresh Build Settings.')


def prepared_export_project(selection, report, work, project):
    """Compile separately. Compiler outputs never become a source directory."""
    base = selection.descriptor.parent
    rows = [row for row in report['files'] if row['root'] == 'project']
    expected = {}
    for row in rows:
        copy_input(base, row['source'], project, row)
        expected[row['destination']] = {k: row[k] for k in ('mode', 'sha256', 'size')}
    if selection.build:
        stage('Building reviewed Release scripts in a private copy')
        snapshot = work/'Compiler'
        for row in rows+report['inputs']:
            if row['source'] == selection.descriptor.name or row in report['inputs'] or row['source'].endswith('.dll'):
                copy_input(base, row['source'], snapshot, row)
        # load_project also validates the saved startup and tour paths.
        for key in ('StartScene', 'CameraTour'):
            if key in selection.config:
                relative = (selection.assets.relative_to(base)/selection.config[key].replace('\\', '/')).as_posix()
                copy_input(base, relative, snapshot, expected[PROJECT+relative])
        hz.script_build(snapshot/selection.descriptor.name, 'Release', intermediate=work/'Build')
        module = real(snapshot/selection.module)
        module.chmod(0o644)
        expected[PROJECT+selection.module] = attributes(module)
        copy_input(snapshot, selection.module, project, expected[PROJECT+selection.module])
    stage('Validating staged native and managed dependencies')
    desc, config, assets = load_project(project/selection.descriptor.name, 'Release')
    validate_project(desc, config, assets, exact_game=True)
    return expected


def assemble(selection, report, template, runtime, destination, name, recheck):
    from internal.branding import apply_identity
    from macos.packaging import sign
    with tempfile.TemporaryDirectory(prefix='.game-', dir=destination) as temp:
        work = Path(temp)
        root = work/(name+'-'+report['target'])
        root.mkdir()
        stage('Staging the reviewed player template')
        for source, entry in runtime.items():
            copy_input(template, source, root, entry)
        expected = dict(runtime)
        expected.update(prepared_export_project(selection, report, work, root/PROJECT))
        stage('Applying application identity and signing locally')
        apply_identity(root, 'Nutella', selection.config)
        metadata = root/RESOURCES/'build.json'
        data = json.loads(metadata.read_bytes())
        data.update(project=selection.descriptor.name, export_plan=report['id'])
        metadata.write_text(json.dumps(data, indent=2)+'\n', encoding='utf-8')
        sign(root/'Nutella.app')
        hz.run(['codesign', '--verify', '--deep', '--strict', root/'Nutella.app'])
        for path in TRANSFORMS:
            expected[path] = attributes(root/path)
        if set(expected) | {'SHA256SUMS'} != {row['destination'] for row in report['files']}:
            raise RuntimeError('Unplanned game output. Refresh Build Settings.')
        stage('Verifying game archive and extracted signature')
        shaders = data['metal_shaders']
        verify_packaged(root/RESOURCES/'shaders', shaders, 'Nutella signed export')
        return write_verified_archive(
            root, destination, expected, platform=hz.SYSTEM, before_publish=recheck,
            check_extracted=lambda tree: verify_packaged(tree/RESOURCES/'shaders', shaders, 'Nutella game extraction'))
