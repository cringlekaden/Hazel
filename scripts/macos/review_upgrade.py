"""Compare the identity of two trusted Mac game ZIPs. No app launch or player data."""
import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import re
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT/'build/tools/python'), str(ROOT/'scripts')]
import yaml
from internal.export_archive import validate_names


def identity(archive, digest):
    if yaml.__version__ != json.loads((ROOT/'scripts/internal/toolchain.json').read_bytes())['pyyaml']:
        raise RuntimeError('Use the prepared checkout with matching PyYAML.')
    with archive.open('rb') as stream:
        actual = hashlib.sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            actual.update(block)
        if actual.hexdigest() != digest:
            raise RuntimeError(f'Wrong SHA-256 for {archive}. Check the trusted export record.')
        stream.seek(0)
        with zipfile.ZipFile(stream) as package:
            names = [entry.orig_filename for entry in package.infolist()]
            validate_names(names)
            tag, = {name.split('/')[0] for name in names}
            app = tag + '/Nutella.app/Contents/'
            resources = app + 'Resources/'
            descriptor = json.loads(package.read(resources + 'build.json'))['project']
            path, = [n for n in names if n.startswith(resources + 'Project/') and n.endswith('.hproj')]
            if path != resources + 'Project/' + descriptor or '/' in descriptor:
                raise RuntimeError(f'Ambiguous game descriptor in {archive}')
            # Compare scalar spellings directly, including YAML values such as On or 001.
            project = yaml.load(package.read(path), Loader=yaml.BaseLoader)['Project']
            namespace = project.get('SaveNamespace', '')
            identifier = plistlib.loads(package.read(app + 'Info.plist'))['CFBundleIdentifier']
    if not isinstance(namespace, str) or not re.fullmatch(r'[a-zA-Z0-9_.-]{0,96}', namespace) or namespace.endswith('.'):
        raise RuntimeError(f'Unsafe SaveNamespace in {archive}')
    stable = namespace or project.get('ScriptProject') or project['Name']
    if not isinstance(stable, str) or not stable or identifier != 'game.' + hashlib.sha256(stable.encode()).hexdigest()[:24]:
        raise RuntimeError(f'Check CFBundleIdentifier and the exact project identity in {archive}')
    return namespace, identifier


def compare(previous, proposed, scratch):
    before, old_id = previous
    after, new_id = proposed
    location = 'Persistence changes' if before or after else 'No persistent saves'
    if before and after:
        with tempfile.TemporaryDirectory(dir=scratch) as root:
            first, second = Path(root)/before, Path(root)/after
            first.mkdir()
            second.mkdir(exist_ok=True)
            location = 'Same save directory' if first.samefile(second) else 'Separate save directories'
    if previous != proposed:
        restore = f'restore SaveNamespace exactly to {before!r}' if before else 'keep SaveNamespace blank'
        raise RuntimeError(f'Incompatible upgrade. {location} on the test volume. '
                           f'SaveNamespace {before!r} → {after!r}, CFBundleIdentifier {old_id} → {new_id}. '
                           f'For an update, {restore}, preserve the original ID, review and export again.')
    return f'{location} on the test volume. SaveNamespace {before!r}, CFBundleIdentifier {old_id}. ' \
           'Matching identity does not establish ownership. Check the game and its save format.'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('previous', type=Path)
    parser.add_argument('previous_sha256')
    parser.add_argument('proposed', type=Path)
    parser.add_argument('proposed_sha256')
    parser.add_argument('--scratch', type=Path, required=True, help='Private test directory on the target volume')
    args = parser.parse_args()
    try:
        print(compare(identity(args.previous, args.previous_sha256),
                      identity(args.proposed, args.proposed_sha256), args.scratch))
    except (RuntimeError, ValueError, KeyError, TypeError, OSError, zipfile.BadZipFile,
            plistlib.InvalidFileException, yaml.YAMLError) as error:
        parser.error(str(error))
