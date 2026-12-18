"""Reviewed Mac creator and template inputs. Game choices remain in export_plan."""
import hashlib
import json
from pathlib import Path

import hazel as hz
from internal.dotnet import runtime_parts
from internal.export_archive import _compare, _record, inventory, validate_names
from internal.managed_tools import CORAL_FILES, runtime_scripts, sdk_root


CATALOG = Path(__file__).with_name('mac_members.json')
STARTER = 'examples/Starters/Starter2D/'


def unique(items):
    result = {}
    for name, value in items:
        if name in result:
            raise RuntimeError('Duplicate inventory key: '+name)
        result[name] = value
    return result


def record(source):
    if source.resolve(strict=True) != source:
        raise RuntimeError('Linked package input: '+str(source))
    return _record(source)


class Inputs:
    """Reserve destinations before copying. Bind transformed bytes only at their producer."""
    def __init__(self):
        self.inputs = {CATALOG: record(CATALOG)}
        self.catalog = json.loads(CATALOG.read_bytes(), object_pairs_hook=unique)
        self.expected = {}
        self.sources = {}
        self.trees = {}

    def require(self, source, pin=None):
        entry = record(source)
        if pin and pin[:2] != [entry['mode'], entry['sha256']]:
            raise RuntimeError('Unreviewed content or mode: '+str(source))
        if self.inputs.setdefault(source, entry) != entry:
            raise RuntimeError('Changed package input: '+str(source))
        return entry

    def reserve(self, name, entry):
        if name in self.expected:
            raise RuntimeError('Duplicate package destination: '+name)
        self.expected[name] = entry

    def add(self, source, name, pin=None):
        self.reserve(name, self.require(source, pin))
        self.sources[name] = source

    def group(self, key, prefix='', remove=''):
        rows = self.catalog[key]
        validate_names(rows)
        for name, pin in rows.items():
            if not name.startswith(remove):
                raise RuntimeError('Unexpected '+key+' source: '+name)
            self.add(hz.ROOT/name, prefix+name[len(remove):], pin)

    def tree(self, folder, empty=()):
        if folder.resolve(strict=True) != folder:
            raise RuntimeError('Linked distribution root: '+str(folder))
        entries = inventory(folder, empty=empty)
        self.trees[folder] = entries, empty
        return entries

    def sample(self):
        rows = self.catalog['starter']
        if len(rows) != 4 or any(len(row) != 6 or not all(row[2:]) for row in rows.values()):
            raise RuntimeError('Incomplete editable starter provenance')
        if {STARTER+n for n in self.tree(hz.ROOT/STARTER, ('Assets/Textures', 'Assets/Prefabs', 'Assets/Scripts/Binaries'))} != set(rows):
            raise RuntimeError('Use a pristine Starter2D sample. Keep edits in a separate project.')
        self.group('starter', 'Project/', STARTER)
        return hz.ROOT/STARTER/'Starter2D.hproj'

    def sdk(self, full):
        # SHA-256 of sorted (relative path, mode, SHA-256) from the pinned
        # upstream osx-arm64 tarball. The setup receipt is never distributed.
        root = sdk_root()
        files = {}
        if full:
            files = self.tree(root, ('metadata',)).copy()
            files.pop('.hazel-dependency.json', None)
        else:
            for path in runtime_parts(root, hz.SYSTEM, hz.PINS['dotnet']):
                key = path.relative_to(root).as_posix()
                if path.is_dir():
                    files.update({key+'/'+k: v for k, v in self.tree(path).items()})
                else:
                    files[key] = self.require(path)
        rows = {n: [r['mode'], r['sha256']] for n, r in files.items()}
        digest = hashlib.sha256(json.dumps(rows, sort_keys=True).encode()).hexdigest()
        if digest != self.catalog['sdk' if full else 'runtime']:
            raise RuntimeError('Unexpected .NET membership, mode or content. Restore the pinned SDK.')
        for name, entry in files.items():
            if full and name.lower().endswith('.pdb'):
                continue
            dest = ('build/dependencies/dotnet/' if full else 'Scripts/dotnet/')+name
            self.reserve(dest, entry)
            self.sources[dest] = root/name

    def resources(self, editor, receipt):
        self.group('resources', remove='Hazel/Resources/')
        if editor:
            self.group('editor', remove='Hazelnut/Resources/')
            self.group('templates', remove='Hazel/Resources/')
        self.sdk(False)
        for name in CORAL_FILES:
            self.add(runtime_scripts('Release')/name, 'Scripts/'+name)
        self.add(hz.binaries('Release')/'Hazel-ScriptCore/Hazel-ScriptCore.dll', 'Scripts/Hazel-ScriptCore.dll')
        for name, digest in receipt.hashes.items():
            self.add(receipt.directory/name, 'shaders/metal/'+name)
            if self.expected['shaders/metal/'+name]['sha256'] != digest:
                raise RuntimeError('Changed Metal input: '+name)
        fixed = self.catalog['fixed']
        for name, pin in fixed.items():
            self.require(hz.ROOT/name, pin)
        for name, dest in [('LICENSE', 'licenses/Hazel/LICENSE'),
                           ('build/dependencies/coral/LICENSE', 'licenses/Coral/LICENSE'),
                           ('Hazel/Resources/shaders/XeGTAO/LICENSE', 'shaders/XeGTAO/LICENSE'),
                           ('Hazel/Resources/shaders/XeGTAO/LICENSE', 'licenses/XeGTAO/LICENSE'),
                           ('Hazel/Resources/fonts/opensans/LICENSE.txt', 'licenses/OpenSans/LICENSE.txt')]:
            self.add(hz.ROOT/name, dest)
        for name in ('LICENSE.txt', 'ThirdPartyNotices.txt'):
            self.add(sdk_root()/name, 'licenses/dotnet/'+name)
        if editor:
            self.add(hz.ROOT/'Hazelnut/vendor/imgui-node-editor/LICENSE', 'licenses/imgui-node-editor/LICENSE')
        for name, pin in self.catalog['notices'].items():
            for source, target in [('Hazel/vendor/', 'vendor/'), ('scripts/dependencies/licenses/', ''),
                                   ('build/dependencies/install/Release-macos-arm64/licenses/', 'shader-tools/')]:
                if name.startswith(source):
                    self.add(hz.ROOT/name, 'licenses/'+target+name[len(source):], pin)
                    break
            else:
                raise RuntimeError('Unclassified notice: '+name)

    def copy(self, root):
        validate_names(self.expected)
        for name, source in self.sources.items():
            hz.copy_changed(source, root/name)

    def generated(self, root, *names):
        for name in names:
            self.reserve(name, record(root/name))

    def check(self, root):
        validate_names(self.expected)
        _compare(self.expected, inventory(root), 'Mac distribution')
        self.recheck_sources()

    def recheck_sources(self):
        for path, entry in self.inputs.items():
            if record(path) != entry:
                raise RuntimeError('Changed distribution input: '+str(path))
        for folder, (entries, empty) in self.trees.items():
            _compare(entries, inventory(folder, empty=empty), 'Distribution inputs')
