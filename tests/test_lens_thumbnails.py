import importlib
import os
import unittest
from pathlib import Path

import tools.lens_thumbnails as lens_thumbnails
from tools.lens_thumbnails import crop_filter, lens_assets


class LensThumbnailTests(unittest.TestCase):
    def test_the_middle_square_is_kept(self):
        self.assertEqual(crop_filter(1280, 720, 256), 'crop=720:720:280:0,scale=256:256:flags=lanczos')
        self.assertEqual(crop_filter(480, 640, 128), 'crop=480:480:0:80,scale=128:128:flags=lanczos')
        with self.assertRaises(ValueError):
            crop_filter(0, 720, 256)

    def test_only_lenses_with_an_asset_are_listed(self):
        catalog = {'lenses': [{'unlockable_id': '1'}, {'unlockable_id': 2}, {'unlockable_id': '3'}, {}],
                   'unlocks': {'1': {'asset': '1-a.asset'}, '2': {'asset': '2-b.asset'}, '3': {}}}
        self.assertEqual(lens_assets(catalog), [('1', '1-a.asset'), ('2', '2-b.asset')])


class LensThumbnailPathTests(unittest.TestCase):
    def tearDown(self):
        for name in ('SNAPKAM_RUNTIME', 'SNAPKAM_BIN', 'SNAPKAM_FACE_MODEL', 'SNAPKAM_CORE_RESOURCES'):
            os.environ.pop(name, None)
        importlib.reload(lens_thumbnails)

    def test_env_overrides_paths(self):
        os.environ.update(SNAPKAM_RUNTIME='/data/runtime', SNAPKAM_BIN='/app/snapkam.exe',
                          SNAPKAM_CORE_RESOURCES='/data/core')
        module = importlib.reload(lens_thumbnails)
        self.assertEqual(module.OUT, Path('/data/runtime/lens-thumbnails'))
        self.assertEqual(module.CATALOG, Path('/data/runtime/ravenous-catalog'))
        self.assertEqual(module.NATIVE, Path('/app/snapkam.exe'))
        self.assertEqual(module.CORE_RESOURCES, Path('/data/core'))


if __name__ == '__main__':
    unittest.main()
