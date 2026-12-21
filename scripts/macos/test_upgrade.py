"""Offline Mac identity review against synthetic game metadata."""
import hashlib
from pathlib import Path
import plistlib
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from review_upgrade import compare, identity


class Upgrade(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.archive = self.root/'game.zip'

    def export(self, key, display='Game', identifier=None, plain=False):
        prefix = 'Game/Nutella.app/Contents/'
        app_id = identifier or 'game.' + hashlib.sha256((key or 'Keeper').encode()).hexdigest()[:24]
        scalar = key if plain else f'"{key}"'
        with zipfile.ZipFile(self.archive, 'w') as package:
            package.writestr(prefix + 'Info.plist', plistlib.dumps(
                dict(CFBundleIdentifier=app_id, CFBundleDisplayName=display)))
            package.writestr(prefix + 'Resources/build.json', '{"project":"Game.hproj"}')
            package.writestr(prefix + 'Resources/Project/Game.hproj',
                             f'Project:\n  Name: Game\n  ScriptProject: Keeper\n  SaveNamespace: {scalar}\n')
        return identity(self.archive, hashlib.sha256(self.archive.read_bytes()).hexdigest())

    def test_update_and_fork(self):
        old = self.export('games.Catch')
        self.assertIn('Same save directory', compare(old, self.export('games.Catch', 'Copy'), self.root))
        with self.assertRaisesRegex(RuntimeError, 'Separate save directories'):
            compare(old, self.export('games.Fork'), self.root)

    def test_case_and_blank(self):
        old = self.export('Keeper')
        with self.assertRaisesRegex(RuntimeError, "restore SaveNamespace exactly to 'Keeper'"):
            compare(old, self.export('keeper'), self.root)
        blank = self.export('')
        self.assertEqual(blank[1], old[1])
        for proposed in (old, self.export('games.Keeper')):
            with self.assertRaisesRegex(RuntimeError, 'keep SaveNamespace blank'):
                compare(blank, proposed, self.root)

    def test_exact_spelling(self):
        for key in ('On', '001', 'False', '2026-12-18'):
            self.assertEqual(self.export(key, plain=True)[0], key)

    def test_exported_identity(self):
        from subprocess import CompletedProcess
        from unittest.mock import patch
        from internal import branding, packaging

        descriptor = self.root/'Game.hproj'
        (self.root/'Assets').mkdir()
        (self.root/'Assets/Start.hazel').touch()
        app = self.root/'Nutella.app/Contents'
        (app/'Resources').mkdir(parents=True)
        plist = app/'Info.plist'
        plist.write_bytes(plistlib.dumps({}))

        # Exercise the real project reader and bundle writer without launching
        # the native descriptor validator or image decoder.
        def icon(command, **kwargs):
            for size in branding.MAC_SIZES:
                (Path(command[-1])/str(size)).write_bytes(bytes(4*size*size))
            return CompletedProcess(command, 0)

        for namespace, script, stable in [('001', 'On', '001'), ('False', 'On', 'False'),
                                          ('', 'On', 'On'), ('', '', '2026')]:
            with self.subTest(namespace=namespace, script=script):
                name = 'Game' if script else '2026'
                text = (f'Project:\n  Version: 1\n  Name: {name}\n  StartScene: Start.hazel\n'
                        '  AssetDirectory: Assets\n  ScriptModulePath: Scripts/Game.dll\n'
                        '  Application: {DisplayName: On, Splash: Hazel}\n')
                if namespace:
                    text += '  SaveNamespace: '+namespace+'\n'
                if script:
                    text += '  ScriptProject: '+script+'\n'
                descriptor.write_text(text)
                with patch('internal.authoring.native_generator', return_value='validator'), \
                        patch('subprocess.run') as run:
                    run.return_value.returncode = 0
                    _, config, _ = packaging.load_project(descriptor)
                self.assertIs(type(config['Version']), int)
                with patch('subprocess.run', side_effect=icon):
                    branding.apply_identity(self.root, 'Nutella', config)
                self.assertEqual(plistlib.loads(plist.read_bytes())['CFBundleDisplayName'], 'On')
                prefix = 'Game/Nutella.app/Contents/'
                with zipfile.ZipFile(self.archive, 'w') as package:
                    package.write(plist, prefix+'Info.plist')
                    package.writestr(prefix+'Resources/build.json', '{"project":"Game.hproj"}')
                    package.write(descriptor, prefix+'Resources/Project/Game.hproj')
                observed = identity(self.archive, hashlib.sha256(self.archive.read_bytes()).hexdigest())
                self.assertEqual(observed, (namespace, 'game.'+hashlib.sha256(stable.encode()).hexdigest()[:24]))

    def test_bad_identity(self):
        self.export('Keeper')
        with self.assertRaisesRegex(RuntimeError, 'SHA-256'):
            identity(self.archive, '0'*64)
        with self.assertRaisesRegex(RuntimeError, 'CFBundleIdentifier'):
            self.export('Keeper', identifier='game.stale')
        with self.assertRaisesRegex(RuntimeError, 'Unsafe'):
            self.export('../Other')


if __name__ == '__main__':
    unittest.main()
