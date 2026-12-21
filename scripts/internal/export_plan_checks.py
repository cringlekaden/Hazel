"""Release selection controls. Run PYTHONPATH=scripts:build/tools/python python3 -B -m internal.export_plan_checks."""
from pathlib import Path
import shutil
import tempfile
import unittest

import hazel as hz
from internal.export_archive import inventory
from internal.export_plan import project_selection
from internal.packaging import copy_project, project_inventory


class SelectionChecks(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix='Hazel content é ')
        self.addCleanup(directory.cleanup)
        self.work = Path(directory.name).resolve()

    def starter(self, name):
        base = self.work/name
        shutil.copytree(hz.ROOT/'examples/Starters'/name, base)
        return base/(name+'.hproj')

    def test_dynamic_body_readiness(self):
        project = self.starter('Starter2D')
        path = 'Assets/Scenes/Body.hazel'
        scene = project.parent/path
        data = """SceneVersion: 3
Scene: Optional level
Presentation: {Mode: DisplayReferred, Background: [0, 0, 0, 1]}
Entities:
  - Entity: 101
    TagComponent: {Tag: Ball}
    Relationship: {Parent: 0, Order: 0}
    TransformComponent: {Translation: [0, 0, 0], Rotation: [0, 0, 0], Scale: [1, 1, 1]}
    StaticCollider3DComponent: {Motion: 2, Primitive: 1, Radius: 0.02, HalfExtents: [1, 1, 1]}
"""
        scene.write_text(data, encoding='utf-8')
        project_selection(project, exclude=[path])
        with self.assertRaisesRegex(RuntimeError, r'Ball.*0[.]05'):
            project_selection(project, include=[path])
        scene.write_text(data.replace('0.02', '0.05'), encoding='utf-8')
        project_selection(project, include=[path])

    def test_build_recipe_isolated(self):
        from internal.managed_tools import trusted_inputs
        assets = self.starter('Starter2D').parent/'Assets'
        scripts = assets/'Scripts'
        stage = self.work/'staging'
        stage.mkdir()
        scripts.mkdir(exist_ok=True)
        recipe = scripts/'HazelScripts.csproj'
        recipe.write_text('<Project Sdk="Microsoft.NET.Sdk"><Target Name="Forbidden"/></Project>', encoding='utf-8')
        with self.assertRaisesRegex(RuntimeError, 'custom build'):
            trusted_inputs(assets, scripts/'Binaries/Starter2D.dll', stage)

    def test_legacy_copy_and_declaration(self):
        project = self.starter('Starter2D')
        base = project.parent
        assets = base/'Assets'
        for name, content in {
            'Assets/unrelated.private-note': 'synthetic control',
            'Assets/Unused.cs': '// synthetic',
            'Assets/ignored.bin': 'unrelated binary',
            '.gitignore': 'Assets/ignored.bin\n',
            'README.md': 'private review',
            'NOTICE.txt': 'example project attribution',
            'Assets/道具 é.csv': 'x,y\n1,2',
        }.items():
            (base/name).write_text(content, encoding='utf-8')
        fixtures = hz.ROOT/'tests/fixtures'
        shutil.copytree(fixtures/'Tutorial/Assets/Fonts', assets/'Fonts')
        shutil.copyfile(fixtures/'AuthoringProject/Assets/Textures/Checkerboard.png', assets/'Away.png')
        start = assets/'Scenes/Start.hazel'
        shared = start.read_text(encoding='utf-8').replace('FontFamily: ""', 'FontFamily: Fonts/Corpus.hfont')
        start.write_text(shared, encoding='utf-8')
        scene = 'Assets/Scenes/Away.hazel'
        (base/scene).write_text(shared.replace('Type: None', 'Type: Texture\n        Texture: Away.png\n        TilingFactor: 1'),
                                encoding='utf-8')
        # Editable projects can retain the starter's empty authoring folders.
        empty = ('Assets/Textures', 'Assets/Prefabs', 'Assets/Scripts/Binaries')
        before = inventory(base, empty=empty)
        legacy = project_selection(project)
        review = {item['source'] for item in legacy.excluded if item['ambiguous']}
        extra = 'Assets/道具 é.csv'
        self.assertEqual(review, {'Assets/ignored.bin', extra, scene, 'Assets/Away.png'})
        files, _ = project_inventory(assets, False, project)
        copied = self.work/'StartupOnly'
        copy_project(project, assets, copied, files)
        self.assertEqual(set(inventory(copied)), {
            'Starter2D.hproj', 'NOTICE.txt', 'Assets/Scenes/Start.hazel',
            'Assets/Fonts/Corpus.hfont', 'Assets/Fonts/Corpus.ttf', 'Assets/Fonts/Corpus-NOTICE.txt',
        })

        declared = project_selection(project, [scene, extra], ['Assets/ignored.bin'])
        self.assertFalse(any(item['ambiguous'] for item in declared.excluded))
        self.assertEqual(set(declared.reasons), set(legacy.reasons) | {scene, extra, 'Assets/Away.png'})
        self.assertEqual(declared.reasons['Assets/Away.png'], {'Required by Scenes/Away.hazel'})
        self.assertEqual(declared.reasons['Assets/Fonts/Corpus.ttf'],
                         {'Required by Scenes/Start.hazel', 'Required by Scenes/Away.hazel'})
        repeated = project_selection(project, [extra, scene], ['Assets/ignored.bin'])
        self.assertEqual(declared, repeated)
        self.assertEqual(inventory(base, empty=empty), before)
        with self.assertRaisesRegex(RuntimeError, 'Required files'):
            project_selection(project, [scene], ['Assets/Away.png'])
        (assets/'Away.png').unlink()
        with self.assertRaisesRegex(RuntimeError, 'Away'):
            project_selection(project, [scene])

    def test_review_baseline_and_source_drift(self):
        from unittest.mock import patch
        from internal import export_plan as planner
        project = self.starter('Starter2D')
        base = project.parent
        path = base/'Assets/Scenes/Start.hazel'
        (base/'Assets/unrelated.private-note').write_text('local')
        (base/'Assets/Unused.cs').write_text('local')
        extra = base/'Assets/Away.csv'
        extra.write_text('left')
        output = self.work/'out'
        settings = project.with_name(project.name+'.build.json')
        review = self.work/'preview.json'
        import json
        def refresh(**options):
            planner.export_game(project, output, 'Trial', review=review, **options)
            return json.loads(review.read_bytes())
        # Replace the expensive platform producer, retain native selection and real hashes.
        with patch.object(planner, 'template_for', return_value=(self.work, None)), \
                patch.object(planner, 'template_inventory', return_value={}):
            old = refresh()
            self.assertEqual(old['removed'], [planner.PROJECT+'Assets/Away.csv',
                                               planner.PROJECT+'Assets/unrelated.private-note'])
            self.assertTrue(old['blockers'])
            self.assertFalse(settings.exists())
            decision = ['Assets/Away.csv']
            preview = refresh(include=decision)
            self.assertEqual(preview, refresh(include=decision))
            extra.write_text('LEFT')
            with self.assertRaisesRegex(RuntimeError, 'changed after review'):
                refresh(include=decision, save=preview['id'])
            self.assertFalse(settings.exists())
            extra.write_text('left')
            saved = refresh(include=decision, save=preview['id'])
            self.assertTrue(saved['saved'])
            self.assertEqual(saved['id'], refresh()['id'])
            self.assertFalse(saved['removed'])
            moved = self.work/'another location'
            shutil.copytree(base, moved)
            planner.export_game(moved/project.name, output, 'Game', review=review)
            self.assertEqual(saved['id'], json.loads(review.read_bytes())['id'])
            current = planner.project_selection(project, decision)
            previous = planner.choices(settings)
            def check():
                planner.check_current(saved, current, settings, previous, self.work, {})
            check()
            extra.write_text('LEFT')
            with self.assertRaisesRegex(RuntimeError, 'Away.csv'):
                check()
            with self.assertRaisesRegex(RuntimeError, 'stale'):
                planner.export_game(project, output, 'Game', plan_id=saved['id'])
            self.assertFalse(list(output.iterdir()))
            self.assertTrue(any(r['change'] == 'changed' and r['source'] == decision[0] for r in refresh()['files']))
            self.assertIn(planner.PROJECT+decision[0], refresh(exclude=decision)['removed'])
            extra.unlink()
            extra.symlink_to(path)
            with self.assertRaisesRegex(RuntimeError, 'link'):
                check()
            extra.unlink()
            extra.write_text('left')
            (base/'Assets/New.png').write_bytes(b'new')
            with self.assertRaisesRegex(RuntimeError, 'membership'):
                check()
            with self.assertRaisesRegex(RuntimeError, 'outside'):
                planner.export_game(project, base/'Assets/output', 'Game')
            self.assertFalse((base/'Assets/output').exists())

    def test_protected_choices_and_links(self):
        project = self.starter('Starter2D')
        for name in ('Unused.cs', 'save.save', 'password.txt', 'token.json', 'unrelated.private-note'):
            (project.parent/'Assets'/name).write_bytes(b'synthetic')
            with self.subTest(name=name), self.assertRaisesRegex(RuntimeError, 'Protected'):
                project_selection(project, ['Assets/'+name])
        for names in (['Assets/Pic.png', 'Assets/pic.png'], ['Assets/é.txt', 'Assets/e\u0301.txt']):
            with self.assertRaisesRegex(RuntimeError, 'collision'):
                project_selection(project, names)
        with self.assertRaisesRegex(RuntimeError, 'Unsafe'):
            project_selection(project, ['Assets/../outside.txt'])
        outside = self.work/'outside.txt'
        outside.write_bytes(b'synthetic private file')
        (project.parent/'Assets/link.txt').symlink_to(outside)
        with self.assertRaisesRegex(RuntimeError, 'link'):
            project_selection(project)

    def test_notice_boundaries(self):
        from unittest.mock import patch
        project = self.starter('Starter2D')
        assets = project.parent/'Assets'
        selected = ['Model/generations/live/Mesh.hgeom', 'Prepared/LUT/current.hlight']
        retained = ['Model/NOTICE.txt', 'Model/generations/live/LICENSE', 'Prepared/LUT/OFL.txt']
        unrelated = ['Prepared/old/NOTICE.txt', 'Old/GENERATIONS/retired/LICENSE',
                     'A.henv.PREPARED/old/Credits.txt', 'Archive/SOURCE/NOTICE.txt']
        for name in selected + retained + unrelated + ['A.henv.PREPARED/old/private.txt']:
            path = assets/name
            path.parent.mkdir(exist_ok=True, parents=True)
            path.write_bytes(b'synthetic')
        report = {'scripts': {}, 'dependencies': {'Scenes/Start.hazel': selected}}
        with patch('internal.export_plan.native_closure', return_value=report):
            selection = project_selection(project)
            for path in selected + retained:
                self.assertIn('Assets/'+path, selection.reasons)
            for path in unrelated:
                self.assertNotIn('Assets/'+path, selection.reasons)
            self.assertFalse(any(item['ambiguous'] for item in selection.excluded))
            with self.assertRaisesRegex(RuntimeError, 'Protected'):
                project_selection(project, ['Assets/A.henv.PREPARED/old/private.txt'])

    def test_only_accepted_assets_and_missing_preparation(self):
        project = self.starter('Starter3D')
        base = project.parent
        native = base/'Assets/Native'
        accepted = next((native/'Direct_v1/generations').glob('*/UnitCube.hgeom'))
        specular = next((native/'Environment_v1/Neutral.henv.prepared').glob('*/Specular.hlight'))
        for current in (accepted, specular):
            stale = current.parent.parent/'aaaaaaaaaaaaaaaa'/current.name
            stale.parent.mkdir()
            stale.write_bytes(b'obsolete')
        selection = project_selection(project)
        self.assertIn(accepted.relative_to(base).as_posix(), selection.reasons)
        self.assertIn(specular.relative_to(base).as_posix(), selection.reasons)
        self.assertEqual(sum(name.endswith('.hlight') for name in selection.reasons), 4)
        self.assertFalse(any('aaaaaaaaaaaaaaaa' in name for name in selection.reasons))
        self.assertIn('Assets/Native/Direct_v1/NOTICE.txt', selection.reasons)
        self.assertIn('Assets/Native/Environment_v1/NOTICE.txt', selection.reasons)
        specular.unlink()
        with self.assertRaisesRegex(RuntimeError, 'Start.hazel'):
            project_selection(project)


if __name__ == '__main__':
    unittest.main(verbosity=2)
