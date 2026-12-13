"""Small identity controls using the actual Release auditor and native staging code."""
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import tempfile

import hazel as hz
from internal.branding import apply_identity, check_art, png
from internal.packaging import load_project, project_inventory


def check_identity():
    hz.yaml_tools()
    check_art(hz.ROOT)
    with tempfile.TemporaryDirectory(prefix='Hazel identity ') as temp:
        root = Path(temp)
        resources = root/'Nutella.app/Contents/Resources' if hz.SYSTEM == 'macos' else root/'Resources'
        shutil.copytree(hz.ROOT/'Hazel/Resources/Brand', resources/'Brand')
        executable = root/'Nutella.exe'
        if hz.SYSTEM == 'windows':
            shutil.copy2(hz.binaries('Release')/'Nutella/Nutella.exe', executable)
            assert b'\x89PNG' in executable.read_bytes()
        if hz.SYSTEM == 'macos':
            (resources.parent/'Info.plist').write_bytes(plistlib.dumps({'CFBundleExecutable': 'Nutella'}))
        project = resources/'Project' if hz.SYSTEM == 'macos' else root
        shutil.copytree(hz.ROOT/'examples/Starters/Starter2D', project, dirs_exist_ok=True)
        descriptor = project/'Starter2D.hproj'
        assets = project/'Assets'
        for name in ('hud_player_yellow.png', 'background_clouds.png'):
            shutil.copy2(hz.ROOT/'examples/Platformer/Assets/Art'/name, assets/name)

        def stage(title, source):
            _, config, _ = load_project(descriptor, 'Release')
            files, _ = project_inventory(assets, False, descriptor)
            if 'Application' in config:
                assert assets/'hud_player_yellow.png' in files and assets/'background_clouds.png' in files
            apply_identity(root, 'Nutella', config)
            with tempfile.TemporaryDirectory() as scratch:
                tool = hz.binaries('Release')/'SpriteAssetAudit'/('SpriteAssetAudit'+hz.EXECUTABLE_SUFFIX)
                subprocess.run([tool, '--icon', source.parent, source.name, scratch], check=True)
                expected = png(256, (Path(scratch)/'256').read_bytes())
            if hz.SYSTEM == 'windows':
                assert expected in executable.read_bytes(), 'Incorrect PE icon'
            elif hz.SYSTEM == 'macos':
                fields = plistlib.loads((resources.parent/'Info.plist').read_bytes())
                assert fields['CFBundleDisplayName'] == title
                assert expected in (resources/fields['CFBundleIconFile']).read_bytes()
            else:
                assert (root/'Application.png').read_bytes() == expected
                dest = root/'desktop'/title
                subprocess.run([root/'install-desktop.sh'], env=dict(os.environ, XDG_DATA_HOME=str(dest)), check=True)
                entry = next(dest.rglob('*.desktop')).read_text(encoding='utf-8')
                assert 'Name='+title+'\n' in entry and 'Icon='+str(root/'Application.png')+'\n' in entry
            return expected

        default = stage('Starter 2D', resources/'Brand/icon.png')
        with descriptor.open('a', encoding='utf-8') as stream:
            stream.write('\n  Application: {DisplayName: Moon Garden, Icon: hud_player_yellow.png, Splash: Custom, SplashImage: background_clouds.png}\n')
        assert default != stage('Moon Garden', assets/'hud_player_yellow.png')
        for name in ('hud_player_yellow.png', 'background_clouds.png'):
            image = assets/name
            original = image.read_bytes()
            for bad in (None, b'not an image'):
                if bad is None:
                    image.unlink()
                else:
                    image.write_bytes(bad)
                try:
                    project_inventory(assets, False, descriptor)
                except RuntimeError as error:
                    assert name in str(error) and 'restore defaults' in str(error), str(error)
                else:
                    raise RuntimeError('Invalid branding image accepted: '+name)
            image.write_bytes(original)
        print('PASS: default and custom application resources, project dependencies and invalid image rejection')
