"""Run the fresh character journey against matched installed Release archives."""
from pathlib import Path
import shutil
import sys
import tempfile
from qualify_editor_setup import extract, private_profile, run, sandbox, verify_archive


def main(packages, root):
    checkout = Path(__file__).resolve().parents[2]
    editor = 'Hazelnut-macos-arm64-Release'
    toolkit = 'HazelAuthoringTools-v1-macos-arm64-Release'
    installation = root/editor
    tools = root/toolkit/'HazelAuthoringTools'
    for name in (editor, toolkit):
        if not (root/name).exists():
            extract(packages/(name+'.zip'), root)
    app = installation/'Hazelnut.app'
    link = installation/'HazelAuthoringTools'
    if not link.exists():
        link.symlink_to(tools)
    work = Path(tempfile.mkdtemp(dir=root)).resolve()
    (work/'export').mkdir()
    (work/'.surveyor-fixture').touch()
    shutil.copytree(checkout/'tests/fixtures/AssetRelocation/Surveyor/Assets/Characters/Surveyor/source', work/'source')
    contents = installation/'SurveyorProbe.app/Contents'
    binary = contents/'MacOS/MigrationEditorSmoke'
    binary.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(checkout/'bin/Release-macos-arm64/MigrationEditorSmoke/MigrationEditorSmoke', binary)
    shutil.copy2(app/"Contents/MacOS/HazelProject", binary.parent/"HazelProject")
    if not (contents/'Resources').exists():
        (contents/'Resources').symlink_to(app/'Contents/Resources', target_is_directory=True)
    run('codesign', '--force', '--sign', '-', binary, cwd=work)
    policy = sandbox(checkout, (installation, tools))
    env = dict(private_profile(work), HAZEL_TEST_SURVEYOR='1')
    for reopen in (False, True):
        if reopen:
            env['HAZEL_TEST_SURVEYOR_REOPEN'] = '1'
        run('sandbox-exec', '-p', policy, binary, '--installed-setup', work, 'metal', cwd=work, env=env)
    run('codesign', '--verify', '--deep', '--strict', app, cwd=work)
    run('sandbox-exec', '-p', policy, app/'Contents/MacOS/Hazelnut', '--metal', '--no-restore',
        '--project', work/'Field/Field.hproj', '--smoke-test', cwd=work, env=private_profile(work/'production'))
    name = 'Field-macos-arm64-Release'
    relocated = work/'relocated'
    extract(work/'export'/(name+'.zip'), relocated)
    verify_archive(relocated/name)
    player = relocated/name/'Nutella.app'
    run('codesign', '--verify', '--deep', '--strict', player, cwd=relocated)
    policy = sandbox(checkout, (player,), (installation, tools, work/'Field', work/'source'))
    run('sandbox-exec', '-p', policy, player/'Contents/MacOS/Nutella', '--metal', '--smoke-test',
        cwd=relocated, env=private_profile(relocated/'profile'))


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='Surveyor ') as folder:
        main(Path(sys.argv[1]).resolve(), Path(folder).resolve())
