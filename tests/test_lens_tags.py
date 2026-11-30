import importlib
import os
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools'))
import lens_tags
from lens_tags import lens_assets, tags_from_report


class LensTagsTest(unittest.TestCase):
    def test_kinds_come_from_what_was_drawn(self):
        report = 'faces: 1\nface drawn: order 2 Mask\nmesh drawn: order 3 Hat\nliquify drawn: 2 of 2 point(s)\nstretch drawn: order 1 S\n'
        self.assertEqual(tags_from_report(report, 0), {'tags': ['mask', '3d', 'warp'], 'complete': True})

    def test_only_full_frame_effects_is_a_filter(self):
        self.assertEqual(tags_from_report('drawn: order 0 Grade\npost effects drawn: 1, skipped: 0\n', 0)['tags'], ['filter'])
        self.assertEqual(tags_from_report('drawn: order 0 Grade\nimage drawn: order 1 Frame\n', 0)['tags'], ['overlay'])

    def test_skipped_parts_make_it_incomplete(self):
        self.assertEqual(tags_from_report('mesh skipped: order 1 X: reason\neye colour drawn: order 2 E\n', 3),
                         {'tags': ['eyes'], 'complete': False})

    def test_a_lens_that_did_not_load_has_no_kinds(self):
        self.assertEqual(tags_from_report('face drawn: order 2 Mask\n', 2), {'tags': [], 'complete': False})

    def test_assets_with_a_path_are_left_out(self):
        catalog = {'lenses': [{'unlockable_id': 1}, {'unlockable_id': 2}, {'unlockable_id': 3}],
                   'unlocks': {'1': {'asset': 'a.asset'}, '2': {'asset': '../b.asset'}}}
        self.assertEqual(lens_assets(catalog), [('1', 'a.asset')])


PATH_VARIABLES = ('SNAPKAM_RUNTIME', 'SNAPKAM_BIN', 'SNAPKAM_FACE_MODEL', 'SNAPKAM_CORE_RESOURCES')


class LensTagsPathTest(unittest.TestCase):
    def tearDown(self):
        for name in PATH_VARIABLES:
            os.environ.pop(name, None)
        importlib.reload(lens_tags)

    def test_defaults_stay_in_the_source_tree(self):
        for name in PATH_VARIABLES:
            os.environ.pop(name, None)
        module = importlib.reload(lens_tags)
        self.assertEqual(module.OUT, module.ROOT / 'runtime/lens-tags.json')
        self.assertEqual(module.NATIVE, module.ROOT / 'native/build/snapkam')
        self.assertEqual(module.CORE_RESOURCES, module.ROOT / 'Snap Camera/CoreResources.bundle')

    def test_env_overrides_paths(self):
        os.environ.update(SNAPKAM_RUNTIME='/data/runtime', SNAPKAM_BIN='/app/snapkam.exe',
                          SNAPKAM_FACE_MODEL='/data/model.dat', SNAPKAM_CORE_RESOURCES='/data/core')
        module = importlib.reload(lens_tags)
        self.assertEqual(module.OUT, Path('/data/runtime/lens-tags.json'))
        self.assertEqual(module.CATALOG, Path('/data/runtime/ravenous-catalog'))
        self.assertEqual(module.NATIVE, Path('/app/snapkam.exe'))
        self.assertEqual(module.FACE_MODEL, Path('/data/model.dat'))
        self.assertEqual(module.CORE_RESOURCES, Path('/data/core'))


if __name__ == '__main__':
    unittest.main()
