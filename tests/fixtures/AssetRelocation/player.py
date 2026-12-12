"""Verify and run the relocated native editor export outside the checkout (macOS)."""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'scripts/macos'))
from qualify_editor_setup import extract, private_profile, sandbox, verify_archive


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path)
    parser.add_argument('--backend', choices=('metal', 'opengl'), default='metal')
    args = parser.parse_args()
    archive = args.archive.resolve()
    with tempfile.TemporaryDirectory(prefix='Relocated Cairn ') as scratch:
        work = Path(scratch).resolve()
        extract(archive, work)
        package = work / archive.stem
        verify_archive(package)
        app = package / 'Nutella.app'
        shipped = app / 'Contents/Resources/Project/Assets'
        assert (shipped / 'Surveyor/Field suit.hprefab').is_file()
        assert (shipped / 'Surveyor/MeasuredStep.hclips').is_file()
        assert not (shipped / 'Characters/Surveyor').exists()
        assert not any(p.name.startswith('.hazel-relocation') for p in shipped.rglob('*'))
        subprocess.run(['/usr/bin/codesign', '--verify', '--deep', '--strict', app], check=True)
        developer = Path(os.environ.get('DEVELOPER_DIR') or
                         subprocess.check_output(['/usr/bin/xcode-select', '-p'], text=True).strip())
        hidden = [developer, Path('/opt/homebrew'), Path('/Library/Frameworks/Mono.framework'), archive.parent]
        policy = sandbox(ROOT, readonly=(app,), hidden=hidden)
        policy += ' (deny file-read* (regex #"/HazelAuthoringTools(/|$)"))'
        policy += ' (deny file-read* (regex #"/Xcode[^/]*[.]app/Contents/Developer(/|$)"))'
        policy += ' (deny process-exec (regex #"/(xcodebuild|xcrun|clang|metal|metallib|mcs|mono|premake5|dotnet)$"))'
        prefix = ['/usr/bin/sandbox-exec', '-p', policy]
        for denied in [ROOT / 'premake5.lua', ROOT / 'bin/Release-macos-arm64/HazelProject/HazelProject', archive]:
            assert denied.is_file()
            probe = subprocess.run([*prefix, '/bin/cat', denied], cwd=work, capture_output=True)
            assert probe.returncode != 0, f'Denial probe could read {denied}'
        result = subprocess.run([*prefix, app / 'Contents/MacOS/Nutella', '--' + args.backend, '--smoke-test'],
                                cwd=work, env=private_profile(work), stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, timeout=90)
        print(result.stdout, end='')
        result.check_returncode()
        assert '60 rendered frames minimum met' in result.stdout and 'SMOKE PASS:' in result.stdout
        print('PASS relocatable archive SHA-256', hashlib.sha256(archive.read_bytes()).hexdigest())


if __name__ == '__main__':
    main()
