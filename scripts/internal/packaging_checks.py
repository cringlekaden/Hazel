"""Focused native requirement/managed closure and archive-publication contracts."""
import hashlib
import os
import subprocess
from pathlib import Path
import tempfile

import hazel as hz


def reimport_inventory_contract(working):
    import json
    import shutil
    import yaml
    from internal.packaging import authored_files, copy_project, project_inventory

    project = working/'SidecarProject'
    shutil.copytree(hz.ROOT/'tests/fixtures/AuthoringProject', project)
    descriptor = project/'Authoring.hproj'
    assets = project/'Assets'
    source = assets/'Artist'/'Model'
    shutil.copytree(hz.ROOT/'tests/fixtures/gltf/MeshoptCubeTest', source)
    original = source/'MeshoptCubeTest.gltf'
    # One model binding exercises reimport without the corpus's deliberately
    # duplicated meshes (the same cube encoded with different compression).
    document = json.loads(original.read_text(encoding='utf-8'))
    document['meshes'] = document['meshes'][:1]
    document['nodes'] = [{'mesh':0}]
    document['scenes'] = [{'nodes':[0]}]
    document.pop('animations',None)
    original.write_text(json.dumps(document),encoding='utf-8')
    importer = hz.binaries('Release')/'HazelProject'/('HazelProject'+hz.EXECUTABLE_SUFFIX)
    env = os.environ.copy()
    env['HAZEL_RESOURCES'] = str(hz.ROOT/'Hazel/Resources')
    def invoke(*arguments):
        result = subprocess.run([str(importer), *map(str,arguments)],env=env,capture_output=True,text=True)
        if result.returncode:
            raise RuntimeError(result.stdout+result.stderr)
    invoke('import-gltf',descriptor,original,'Imported/Cube')
    base = assets/'Imported/Cube'
    manifest = base/'Import.himport'
    accepted = lambda: yaml.safe_load(manifest.read_text(encoding='utf-8'))['Import']
    relocation_lock = assets/'.hazel-relocation.lock'
    assert relocation_lock.is_file() and relocation_lock not in set(authored_files(assets))
    journal = assets/'.hazel-relocation'
    journal.mkdir()
    try:
        try:
            list(authored_files(assets))
        except RuntimeError as error:
            assert 'relocation' in str(error)
        else:
            raise AssertionError('Export accepted a pending asset relocation')
    finally:
        journal.rmdir()
    old_geometry = {assets/item['Geometry'] for item in accepted()['Meshes']}
    document['asset']['generator'] = 'Changed source provenance'
    original.write_text(json.dumps(document),encoding='utf-8')
    invoke('reimport-glb',descriptor,'Imported/Cube/Import.himport','--source','project')
    generation = accepted()
    geometry = {assets/item['Geometry'] for item in generation['Meshes']}
    assert old_geometry.isdisjoint(geometry) and '/generations/' in generation['Source']
    orphan = base/'generations/aaaaaaaaaaaaaaaa/source/private.bin'
    orphan.parent.mkdir(parents=True)
    orphan.write_bytes(b'unaccepted')
    (orphan.parent/'Import.himport').write_bytes(b'incomplete generation')
    scene = assets/'Scenes/Example.hazel'
    text = yaml.safe_load(scene.read_text(encoding='utf-8'))
    text['Entities'][0]['SpriteRendererComponent']['TexturePath'] = 'Artist/Model/col0.png'
    scene.write_text(yaml.safe_dump(text,sort_keys=False),encoding='utf-8')
    from internal.export_plan import project_selection
    # This import isn't bound to Example. Only the explicit manifest selects it.
    assert geometry.isdisjoint(project_inventory(assets,False,descriptor)[0])
    selected = project_selection(descriptor, ['Assets/Imported/Cube/Import.himport'])
    files = [project/name for name in selected.reasons if name.startswith('Assets/')]
    destination = working/'RelocatedSidecars'
    copy_project(descriptor,assets,destination,files)
    copied = {assets/p.relative_to(destination/'Assets') for p in (destination/'Assets').rglob('*') if p.is_file()}
    assert geometry <= copied and old_geometry.isdisjoint(copied) and orphan not in copied
    assert source/'col0.png' in copied and source/'col1.png' not in copied and source/'MeshoptCubeTest.bin' not in copied
    assert not any(base/'source' in p.parents or (base/'generations' in p.parents and p not in geometry) for p in copied)
    print('PASS: reimported glTF source sidecars and retired generations excluded, accepted geometry and independently bound source image retained')


def linux_closure_contract(working):
    from unittest.mock import patch
    from internal import packaging

    host = working/'host/libX11.so.6'
    host.parent.mkdir()
    host.write_bytes(b'from system')
    package = working/'desktop'
    staged = package/'lib'/host.name
    helper = package/'HazelProject'
    roots = [package/'Hazelnut', helper]
    runtime = package/'dotnet'

    def resolve(root):
        if root not in roots:
            return {}
        return {host.name: staged if staged.exists() else host}

    with patch.object(hz, 'SYSTEM', 'linux'), patch.dict(hz.TARGET, export_supported=True), \
         patch.object(packaging, 'linux_license') as notice, patch.object(packaging, 'linux_dependencies', resolve):
        packaging.native_closure(roots, package, runtime)
        assert staged.read_bytes() == host.read_bytes()
        notice.assert_called_once_with(host, package/'licenses/native')
        staged.unlink()
        other = working/'second/libX11.so.6'
        other.parent.mkdir()
        other.write_bytes(b'incompatible')
        with patch.object(packaging, 'linux_dependencies', lambda root: {host.name: other} if root == helper else resolve(root)):
            try:
                packaging.native_closure(roots, package, runtime)
            except RuntimeError as error:
                assert 'Conflicting native dependency libX11.so.6' in str(error)
            else:
                raise AssertionError('Conflicting sonames were accepted')


def content_only_contracts():
    from internal.packaging import load_project, validate_project, package
    from internal.testing.projects import snapshot
    from internal.authoring import create_project
    from internal.package_tests import extract_verified
    hz.yaml_tools() # Reuse the checkout-owned pin in this fresh test-packages process.
    import yaml
    with tempfile.TemporaryDirectory(prefix='Hazel package contracts é ') as temp:
        working=Path(temp)
        linux_closure_contract(working)
        reimport_inventory_contract(working)
        descriptor=snapshot('RenderingReference',working/'reference','RenderingReference.hproj')
        assets=descriptor.parent/'Assets'
        module=assets/'Scripts/Binaries/RenderingReference.dll'
        assert not module.exists(), 'Content-only fixture unexpectedly has a compiled stub'
        # Keep the authored lighting scene and its assets in the full audit.
        # Only the disposable content-only copy omits its animated light script.
        lights=assets/'Scenes/LocalLights_v1.hazel'
        light_scene=yaml.safe_load(lights.read_text(encoding='utf-8'))
        for entity in light_scene['Entities']:
            if entity.get('ScriptComponent',{}).get('ClassName')=='RenderingReference.LocalLightMotion':
                del entity['ScriptComponent']
        lights.write_text(yaml.safe_dump(light_scene,sort_keys=False,allow_unicode=True),encoding='utf-8')
        artist_input = assets/'Unimported.fbx'
        artist_input.write_bytes(b'private source control')
        output=working/'packages'
        # This fixture intentionally exercises all reference scenes, including
        # assets outside the startup closure. Save decisions on its private copy.
        from internal.export_plan import export_game, project_selection
        import json
        selected = [p.relative_to(descriptor.parent).as_posix() for p in assets.rglob('*.hazel')]
        selection = project_selection(descriptor, selected)
        dropped = [r['source'] for r in selection.excluded if r['ambiguous']]
        review = working/'review.json'
        export_game(descriptor, output, 'ContentOnly', review=review, include=selected, exclude=dropped)
        export_game(descriptor, output, 'ContentOnly', review=review, include=selected, exclude=dropped,
                    save=json.loads(review.read_bytes())['id'])
        package('Nutella',descriptor,output,'ContentOnly')
        archive=next(output.glob('ContentOnly-*'+('.zip' if hz.SYSTEM in ('windows','macos') else '.tar.gz')))
        accepted=hashlib.sha256(archive.read_bytes()).digest()
        checksum=archive.with_name(archive.name+'.sha256').read_bytes()

        scene=assets/'Scenes/Core_v1-Orthographic.hazel'
        document=yaml.safe_load(scene.read_text(encoding='utf-8'))
        def assign(name):
            document['Entities'][0]['ScriptComponent']={'ClassName':name}
            scene.write_text(yaml.safe_dump(document,sort_keys=False,allow_unicode=True),encoding='utf-8')
        def reject(needle):
            # The no-overwrite guard now precedes any compile. Exercise the
            # original full audit and the independent publication guard.
            try:validate_project(*load_project(descriptor, 'Release'))
            except RuntimeError as error:
                if needle.lower() not in str(error).lower():raise
            else:raise RuntimeError('Invalid project passed full audit')
            try:package('Nutella',descriptor,output,'ContentOnly')
            except RuntimeError as error:
                if 'already exists' not in str(error): raise
            else:raise RuntimeError('Existing package was overwritten')
            assert hashlib.sha256(archive.read_bytes()).digest()==accepted
            assert archive.with_name(archive.name+'.sha256').read_bytes()==checksum

        saved_descriptor=descriptor.read_bytes()
        try:
            for legacy in ({'Backend':'OpenGL'}, {'ShaderLoading':'GLSLCompatibility'}):
                old_project=yaml.safe_load(saved_descriptor)
                old_project['Project']['Rendering']={'Version':1,**legacy}
                old_bytes=yaml.safe_dump(old_project,sort_keys=False,allow_unicode=True).encode('utf-8')
                descriptor.write_bytes(old_bytes)
                reject('Migrate to Automatic')
                assert descriptor.read_bytes()==old_bytes
        finally:
            descriptor.write_bytes(saved_descriptor)

        # Imported CPU resources are required even when their scene is not the
        # runtime start scene. Rejected replacements must preserve the archive.
        geometry=next(assets.rglob('*.hgeom'))
        saved_geometry=geometry.read_bytes()
        try:
            geometry.unlink();reject('')
            geometry.write_bytes(b'corrupt cooked geometry');reject('')
        finally:geometry.write_bytes(saved_geometry)
        image=next((assets/'Reference/Import_v1/Native').rglob('*.tga'))
        saved_image=image.read_bytes()
        try:
            image.unlink();reject('')
        finally:image.write_bytes(saved_image)

        assign('DependencyProbe.Behavior')
        reject('Assigned scripts require')
        module.parent.mkdir(parents=True,exist_ok=True);module.write_bytes(b'corrupt required assembly')
        reject('Package validation failed')

        # Use canonical compiler authoring for a real dependency edge. The
        # reference archive above was produced before any compiler invocation.
        dependency=create_project('Dependency fixture','RequiredDependency',working/'dependency')
        source=dependency.parent/'Assets/Scripts/Source/Example.cs'
        source.write_text('namespace RequiredDependency { public class Payload {} }\n',encoding='utf-8')
        hz.script_build(dependency,'Release')
        dependency_file=dependency.parent/'Assets/Scripts/Binaries/RequiredDependency.dll'
        staged_dependency=module.parent/'RequiredDependency.dll'
        hz.copy_changed(dependency_file,staged_dependency)
        sources=assets/'Scripts/Source'
        for file in sources.glob('*.cs'):file.unlink() # Disposable generated fixture only.
        (sources/'Behavior.cs').write_text('namespace DependencyProbe { public class Behavior : Hazel.Entity { public RequiredDependency.Payload Value; } }\n',encoding='utf-8')
        from internal.managed_tools import PROJECT_FILE
        recipe=assets/'Scripts'/PROJECT_FILE
        if not recipe.is_file():
            recipe.write_bytes((hz.ROOT/'Hazel/Resources/Templates'/PROJECT_FILE).read_bytes())
        references = '''  <ItemGroup>
    <Reference Include="RequiredDependency">
      <HintPath>Binaries/RequiredDependency.dll</HintPath>
      <Private>false</Private>
    </Reference>
  </ItemGroup>
'''
        original=recipe.read_text(encoding='utf-8')
        for private in ('true','false'):
            reference=references.replace('<Private>false</Private>',f'<Private>{private}</Private>')
            recipe.write_text(original.replace('</Project>',reference+'</Project>'),encoding='utf-8')
            hz.script_build(descriptor,'Release')
            assert staged_dependency.read_bytes()==dependency_file.read_bytes()
            selected,config,root=load_project(descriptor);validate_project(selected,config,root)
        last_good=module.read_bytes()
        staged_dependency.unlink()
        try:hz.script_build(descriptor,'Release')
        except RuntimeError as error:
            if 'Provide a referenced DLL' not in str(error):raise
        else:raise RuntimeError('Missing sibling was accepted')
        assert module.read_bytes()==last_good
        reject('Dependency is absent')
        hz.copy_changed(dependency_file,staged_dependency)
        assign('Unavailable.AssignedClass');reject('Unavailable compiled script class')
        assign('');module.write_bytes(b'corrupt present assembly')
        reject('Package validation failed')

        extracted=extract_verified(archive,working/'relocated')
        project_root = extracted/'Nutella.app/Contents/Resources/Project' if hz.SYSTEM == 'macos' else extracted
        shipped_assets = project_root / assets.relative_to(descriptor.parent)
        if (any(shipped_assets.rglob('*.cs')) or any(shipped_assets.rglob('*.csproj'))
            or (shipped_assets/'Scripts/premake5.lua').exists() or (shipped_assets/artist_input.name).exists()):
            raise RuntimeError('Player archive contains managed authoring or raw model sources')
        if hz.SYSTEM=='macos':
            from internal.managed_tools import sdk_root
            from macos.qualification import product_acceptance
            logs=hz.ROOT/'build/testing/packages/macos';logs.mkdir(parents=True,exist_ok=True)
            cwd=working/'unrelated cwd';cwd.mkdir()
            product_acceptance('Nutella',extracted/'Nutella.app',cwd,logs,sdk_root())
        print('PASS: native content-only packaging without a script stub, assigned module/class and managed dependency rejection, accepted archive preservation'+
              ('; source/SDK-denied relocated content-only player' if hz.SYSTEM=='macos' else ''),flush=True)
