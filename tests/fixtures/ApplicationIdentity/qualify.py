"""M4 Release editor, descriptor relocation and matched standalone export."""
import argparse
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT/'scripts'))
from macos.qualify_editor_setup import extract, private_profile, sandbox, verify_archive


def check(command, work, env=None):
    result = subprocess.run(command, env=env, cwd=work, text=True, timeout=150,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    print(result.stdout, end='')
    result.check_returncode()
    return result.stdout


def exercise(work, packages, evidence):
    products = ROOT/'bin/Release-macos-arm64'
    for name in ('Game', 'Other'):
        shutil.copytree(ROOT/'examples/Starters/Starter2D', work/name)
    (work/'.branding-fixture').touch()
    project = work/'Game/Starter2D.hproj'
    assets = project.parent/'Assets'
    (assets/'Art').mkdir()
    for name in ('hud_player_yellow.png', 'background_clouds.png'):
        shutil.copy2(ROOT/'examples/Platformer/Assets/Art'/name, assets/'Art'/name)
    env = private_profile(work)
    resources = products/'Hazelnut/Resources'
    env.update(HAZEL_RESOURCES=str(resources), HAZEL_DOTNET=str(resources/'Scripts/dotnet'),
               HAZEL_CORAL=str(resources/'Scripts'), HAZEL_TEST_BRANDING='1', HAZEL_EDITOR_RECORD=str(work/'captures'))
    check([products/'MigrationEditorSmoke/MigrationEditorSmoke', '--installed-setup', work, 'metal'], work, env)
    evidence.mkdir(exist_ok=True, parents=True)
    for capture in (work/'captures').glob('*.ppm'):
        check(['sips', '-s', 'format', 'png', capture, '--out', evidence/(capture.stem+'.png')], work)
    check([products/'MigrationSceneFoundationSmoke/MigrationSceneFoundationSmoke', '--relocate',
           project, 'Art', 'Game Art'], work)
    text = project.read_text()
    assert 'Game Art/hud_player_yellow.png' in text and 'Game Art/background_clouds.png' in text

    def unpack(archive):
        extract(archive, work/'Relocated')
        destination = work/'Relocated'/archive.stem
        verify_archive(destination)
        return destination

    runtime = unpack(packages/'Nutella-macos-arm64-Release.zip')
    editor = unpack(packages/'Hazelnut-macos-arm64-Release.zip')
    tools = unpack(packages/'HazelAuthoringTools-v1-macos-arm64-Release.zip')/'HazelAuthoringTools'
    metadata = json.loads((editor/'Hazelnut.app/Contents/Resources/build.json').read_text())
    manifest = json.loads((tools/'authoring-tools.json').read_text())
    assert metadata['authoring_identity'] == manifest['editor']
    for key in ('platform', 'architecture', 'configuration', 'commit', 'managed_runtime'):
        assert metadata[key] == manifest[key], key
    prefix = ['/usr/bin/sandbox-exec', '-p', sandbox(ROOT, readonly=(tools, editor, runtime))]
    command = [*prefix, sys.executable, tools/'scripts/hazel.py', '--authoring-cache', work/'Cache',
               'editor-export', project, '--name', 'MoonGarden', '--output', work/'Exports']
    check(command, work, dict(os.environ, PYTHONDONTWRITEBYTECODE='1'))
    custom = unpack(work/'Exports/MoonGarden-macos-arm64-Release.zip')
    assert (custom/'Nutella.app/Contents/Resources/Project/Starter2D.hproj').read_text() == text
    for name in ('background_clouds.png', 'hud_player_yellow.png'):
        shipped = custom/'Nutella.app/Contents/Resources/Project/Assets/Game Art'/name
        assert shipped.read_bytes() == (assets/'Game Art'/name).read_bytes()
    project.write_text(text.replace('Splash: Custom','Splash: Disabled').replace('    SplashImage: "Game Art/background_clouds.png"\n',''))
    check(command, work, dict(os.environ, PYTHONDONTWRITEBYTECODE='1'))
    disabled = work/'Disabled'
    extract(work/'Exports/MoonGarden-macos-arm64-Release.zip', disabled)
    disabled = disabled/'MoonGarden-macos-arm64-Release'
    verify_archive(disabled)

    def launch(folder, host, display, splash, backend='metal'):
        app = folder/(host+'.app')
        check(['/usr/bin/codesign', '--verify', '--strict', '--deep', app], work)
        info = plistlib.loads((app/'Contents/Info.plist').read_bytes())
        assert info['CFBundleDisplayName'] == display
        build = json.loads((app/'Contents/Resources/build.json').read_text())
        assert build['managed_runtime'] == manifest['managed_runtime']
        assert build['commit'] == manifest['commit']
        icon = app/'Contents/Resources'/info['CFBundleIconFile']
        check(['/usr/bin/iconutil', '-c', 'iconset', icon, '-o', work/(folder.parent.name+host+display+backend+'.iconset')], work)
        policy = sandbox(ROOT, readonly=(app,), hidden=(tools, project.parent))
        args = ['/usr/bin/sandbox-exec', '-p', policy, app/'Contents/MacOS'/host, '--smoke-test', '--'+backend]
        output = check(args, work, private_profile(work/folder.name))
        assert 'Creating window '+display+' (' in output and 'SMOKE PASS:' in output
        assert ('Startup splash: '+splash in output) if splash else ('Startup splash:' not in output)
        return icon.read_bytes()

    default = launch(runtime, 'Nutella', 'Starter 2D', 'Hazel')
    assert default == launch(editor, 'Hazelnut', 'Hazelnut', 'Hazel')
    changed = launch(custom, 'Nutella', 'Moon Garden', 'Game Art/background_clouds.png')
    assert changed != default
    assert changed == launch(disabled, 'Nutella', 'Moon Garden', '')
    print('PASS: application settings, relocation, installed export and standalone identity')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('packages', type=Path)
    parser.add_argument('evidence', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='Hazel identity ') as tmp:
        exercise(Path(tmp).resolve(), args.packages.resolve(), args.evidence.resolve())
