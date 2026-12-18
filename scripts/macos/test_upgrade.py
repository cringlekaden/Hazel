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
