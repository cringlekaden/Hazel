"""Offline controls. No installed product, compiler or host is launched."""
from pathlib import Path
import os
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from internal.export_archive import inventory, validate_names, verify_archive, write_verified_archive
from internal.mac_inventory import Inputs


class Distribution(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name).resolve()
        self.src = self.root/'in'
        self.src.write_bytes(b'first')
        self.dest = self.root/'Example'
        self.dest.mkdir()
        self.plan = Inputs()
        self.plan.add(self.src, 'asset')
        self.plan.copy(self.dest)
        self.plan.check(self.dest)

    def test_aliases(self):
        for pair in [('one', 'one'), ('d/a', 'D/b'), ('é', 'e\u0301'), ('a', 'a/b'),
                     ('con', 'ok'), ('a/../b', 'ok'), ('a.', 'ok')]:
            self.assertRaises(RuntimeError, validate_names, pair)

    def test_extra(self):
        for name in ('.hidden', 'NOTICE-scratch.txt', 'generations/old/x', 'extra', 'Scripts/helper'):
            file = self.dest/name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.touch()
            self.assertRaises(RuntimeError, self.plan.check, self.dest)
            file.unlink()
            while file.parent != self.dest:
                file = file.parent
                file.rmdir()
        (self.dest/'empty').mkdir()
        self.assertRaises(RuntimeError, self.plan.check, self.dest)

    def test_changed(self):
        member = self.dest/'asset'
        member.write_bytes(b'other')
        self.assertRaises(RuntimeError, self.plan.check, self.dest)
        member.write_bytes(b'first')
        member.chmod(member.stat().st_mode ^ 0o100)
        self.assertRaises(RuntimeError, self.plan.check, self.dest)
        member.unlink()
        self.assertRaises(RuntimeError, self.plan.check, self.dest)
        member.symlink_to(self.src)
        self.assertRaises(RuntimeError, self.plan.check, self.dest)
        member.unlink()
        os.link(self.src, member)
        self.assertRaises(RuntimeError, self.plan.check, self.dest)

    def test_publish(self):
        def publish(callback=None):
            return write_verified_archive(self.dest, self.root, self.plan.expected, platform='test',
                                          before_publish=callback)
        def changed():
            self.src.write_bytes(b'other')
            self.plan.check(self.dest)
        self.assertRaises(RuntimeError, publish, changed)
        self.assertRaises(KeyboardInterrupt, publish, lambda: (_ for _ in ()).throw(KeyboardInterrupt()))
        self.assertEqual(list(self.root.glob('*.zip*')), [])
        archive = publish()
        before = inventory(self.root)
        self.assertRaises(RuntimeError, publish)
        self.assertEqual(inventory(self.root), before)
        import hashlib
        manifest = (self.plan.expected['asset']['sha256']+'  asset\n').encode()
        expected = dict(self.plan.expected, SHA256SUMS=dict(
            mode=0o644, sha256=hashlib.sha256(manifest).hexdigest(), size=len(manifest)))
        verify_archive(archive, 'Example', expected, platform='test')
        with zipfile.ZipFile(archive, 'a') as z:
            extra = zipfile.ZipInfo('Example/extra')
            extra.external_attr = 0o100644 << 16
            z.writestr(extra, 'outside the manifest')
        with self.assertRaisesRegex(RuntimeError, 'Example/extra'):
            verify_archive(archive, 'Example', expected, platform='test')

    def test_yaml_inventory(self):
        plan = Inputs()
        plan.group('yaml')
        # WHEEL names the producer's interpreter and ABI. The installed tools
        # ship the same pinned Python modules and license on every interpreter.
        self.assertFalse(any(name.endswith('/WHEEL') for name in plan.expected))
        self.assertTrue(any(name.endswith('/licenses/LICENSE') for name in plan.expected))
        self.assertIn('build/tools/python/yaml/__init__.py', plan.expected)

    def test_yaml_global_install(self):
        import hazel
        from types import SimpleNamespace
        version = hazel.PINS['pyyaml']
        local = self.root/'build/tools/python/yaml/__init__.py'
        external = SimpleNamespace(__version__=version, __file__=str(self.root/'external/yaml/__init__.py'))

        def install(argv):
            self.assertEqual(argv[argv.index('--target') + 1], local.parents[1])
            local.parent.mkdir(parents=True)
            local.write_text(f'__version__ = {version!r}\n')

        with patch.object(hazel, 'ROOT', self.root), patch.object(sys, 'path', sys.path.copy()), \
             patch.dict(sys.modules, yaml=external), patch('subprocess.run') as pip, \
             patch.object(hazel, 'run', side_effect=install) as run:
            pip.return_value.returncode = 0
            with patch.object(hazel, 'INSTALLED', True):
                self.assertRaises(RuntimeError, hazel.yaml_tools)
                pip.assert_not_called()
            hazel.yaml_tools()
            hazel.yaml_tools()
            run.assert_called_once()
            self.assertEqual(Path(sys.modules['yaml'].__file__), local)

    def test_sdk(self):
        # A coherent SDK with a substituted payload still fails its upstream pin.
        plan = Inputs()
        plan.sdk(False)
        with patch.object(plan, 'tree', return_value={}):
            self.assertRaises(RuntimeError, plan.sdk, False)


if __name__ == '__main__':
    unittest.main()
