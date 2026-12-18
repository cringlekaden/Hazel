"""Run PYTHONPATH=scripts python3 -B -m internal.export_archive_checks from the checkout."""
from pathlib import Path
import stat
import tempfile
import unittest
from unittest.mock import patch
import warnings
import zipfile

from internal import export_archive as export
from internal.dotnet import file_hash


class GameArchiveChecks(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory(prefix='Hazel archive é ')
        self.addCleanup(scratch.cleanup)
        self.directory = Path(scratch.name).resolve()
        self.output = self.directory/'output'
        self.output.mkdir()
        self.root = self.directory/'Game'
        self.player = self.root/'bin'/'Café'
        self.player.parent.mkdir(parents=True)
        self.player.write_bytes(b'player')
        self.player.chmod(0o755)
        self.expected = export.inventory(self.root)
        (self.root/'SHA256SUMS').write_bytes(b'old template manifest')

    def package(self, platform='windows', before_publish=None):
        # ZIP and tar codec controls only. The actual Mac release case separately
        # requires a signed player, so no fake signature is used here.
        return export.write_verified_archive(self.root, self.output, self.expected,
                                             platform=platform, before_publish=before_publish)

    def test_unicode_modes_checksums_and_no_replace(self):
        for platform in ('windows', 'linux'):
            game = self.package(platform)
            sidecar = game.with_name(game.name + '.sha256')
            self.assertEqual(sidecar.read_text(), file_hash(game, 'sha256') + '  ' + game.name + '\n')
            if game.suffix == '.zip':
                with zipfile.ZipFile(game) as archive:
                    self.assertEqual(archive.read('Game/SHA256SUMS').decode(),
                                     file_hash(self.player, 'sha256') + '  bin/Café\n')
                    self.assertEqual(archive.getinfo('Game/bin/Café').external_attr >> 16,
                                     stat.S_IFREG | 0o755)
            previous = export.inventory(self.output)
            with self.assertRaisesRegex(RuntimeError, 'already exists'):
                self.package(platform)
            self.assertEqual(export.inventory(self.output), previous)

    def test_staging_drift_and_symlinks(self):
        self.player.write_bytes(b'forged')
        with self.assertRaisesRegex(RuntimeError, 'Staged game sha256 mismatch'):
            self.package()
        self.player.unlink()
        self.player.symlink_to(self.output)
        with self.assertRaisesRegex(RuntimeError, 'link'):
            self.package()
        self.assertFalse(list(self.output.iterdir()))

    def test_path_rules(self):
        for paths in (['/a'], ['../a'], ['C:/a'], ['a\\b'], ['a//b'], ['a', 'a'],
                      ['a', 'a/b'], ['A/b', 'a/C'], ['é', 'e\u0301'], ['a.', 'a'], ['a\nb']):
            with self.subTest(paths=paths), self.assertRaises(RuntimeError):
                export.validate_names(paths)

    def test_corrupt_members_do_not_publish(self):
        write = export._write

        def inject(archive, *args):
            write(archive, *args)
            with zipfile.ZipFile(archive) as package:
                members = [(item, package.read(item)) for item in package.infolist()]
            with zipfile.ZipFile(archive, 'w') as package:
                for item, content in members:
                    if item.filename == 'Game/bin/Café':
                        if case == 'missing':
                            continue
                        if case == 'altered':
                            content = b'forged'
                        if case == 'mode':
                            item.external_attr = (stat.S_IFREG | 0o644) << 16
                        if case == 'link':
                            item.external_attr = (stat.S_IFLNK | 0o755) << 16
                        if case == 'duplicate':
                            package.writestr(item, content)
                    package.writestr(item, content)
                if case in ('unexpected', 'escape'):
                    extra = zipfile.ZipInfo('Game/extra.bin' if case == 'unexpected' else '../escape')
                    extra.external_attr = (stat.S_IFREG | 0o644) << 16
                    package.writestr(extra, b'extra')

        for case, reason in (('missing', 'missing file'), ('unexpected', 'Unexpected'),
                             ('altered', 'sha256 mismatch'), ('link', 'unsafe archive member'),
                             ('mode', 'mode or size mismatch'), ('duplicate', 'duplicate'),
                             ('escape', 'Unexpected')):
            with self.subTest(case=case), patch.object(export, '_write', inject), warnings.catch_warnings():
                warnings.filterwarnings('ignore', message='Duplicate name:')
                with self.assertRaisesRegex(RuntimeError, reason):
                    self.package()
                self.assertFalse(list(self.output.iterdir()))

    def test_cancel_and_publication_race(self):
        original = self.package()
        accepted = export.inventory(self.output)
        self.root = self.root.rename(self.directory/'Retry')

        def cancel():
            raise KeyboardInterrupt

        with self.assertRaises(KeyboardInterrupt):
            self.package(before_publish=cancel)
        self.assertEqual(export.inventory(self.output), accepted)

        # Force the second create-new to fail after our sidecar was linked.
        # Preserve both the previous pair and the newly arrived unrelated file.
        retry = self.output/'Retry.zip'
        with self.assertRaises(FileExistsError):
            self.package(before_publish=lambda: retry.write_bytes(b'race'))
        self.assertEqual(retry.read_bytes(), b'race')
        self.assertFalse((self.output/'Retry.zip.sha256').exists())
        self.assertEqual(export.inventory(self.output)[original.name], accepted[original.name])
        self.assertEqual(export.inventory(self.output)[original.name+'.sha256'], accepted[original.name+'.sha256'])


if __name__ == '__main__':
    unittest.main(verbosity=2)
