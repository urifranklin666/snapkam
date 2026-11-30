import hashlib
import json
import tempfile
import threading
import unittest
import urllib.error
import urllib.request
from pathlib import Path
from server.server import make_server


class ServerTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        root = Path(self.temp.name)
        self.assets = root / 'assets'
        self.assets.mkdir()
        (self.assets / 'lens.bin').write_bytes(b'archived lens')
        (root / 'private').write_bytes(b'private')
        self.catalog = root / 'catalog.json'
        self.catalog.write_text(json.dumps({'lenses': [{'unlockable_id': '12345678901234567', 'lens_name': 'Example'}]}))
        self.server = make_server(self.catalog, self.assets, port=0)
        self.thread = threading.Thread(target=self.server.serve_forever)
        self.thread.start()
        self.url = 'http://127.0.0.1:%d/snaplocal' % self.server.server_port

    def tearDown(self):
        self.server.shutdown()
        self.thread.join()
        self.server.server_close()
        self.temp.cleanup()

    def request(self, path, data=None):
        body = json.dumps(data).encode() if data is not None else None
        return urllib.request.urlopen(self.url + path, data=body, timeout=3)

    def test_preserve_large_lens_identifier(self):
        with self.request('/vc/v1/explorer/lenses', {'lenses': ['12345678901234567']}) as response:
            self.assertEqual(json.load(response)['lenses'][0]['unlockable_id'], '12345678901234567')

    def test_search_and_empty_results(self):
        with self.request('/vc/v1/explorer/search', {'query': 'EXAMPLE'}) as response:
            self.assertEqual(len(json.load(response)['lenses']), 1)
        with self.request('/vc/v1/explorer/search', {'query': 'absent'}) as response:
            self.assertEqual(json.load(response), {'lenses': []})

    def test_asset_and_path_traversal(self):
        with self.request('/assets/lens.bin') as response:
            self.assertEqual(response.read(), b'archived lens')
        for path in ['/assets/%2e%2e/private', '/assets/link']:
            if path.endswith('link'):
                (self.assets / 'link').symlink_to(self.assets.parent / 'private')
            with self.assertRaises(urllib.error.HTTPError) as result:
                self.request(path)
            self.assertEqual(result.exception.code, 404)
            result.exception.close()

    def test_invalid_body(self):
        with self.assertRaises(urllib.error.HTTPError) as result:
            self.request('/vc/v1/explorer/lenses', {'lenses': 7})
        self.assertEqual(result.exception.code, 400)
        result.exception.close()

    def test_cached_api_and_url_rewrite_without_network(self):
        self.server.cache.mkdir()
        path = '/vc/v1/explorer/top'
        key = hashlib.sha256(b'GET' + path.encode()).hexdigest()
        data = {'lenses': [{'icon_url': 'https://snap-storage.jaku.tv/png/icon'}]}
        (self.server.cache / (key + '.json')).write_text(json.dumps(data))
        with self.request(path) as response:
            self.assertEqual(json.load(response)['lenses'][0]['icon_url'],
                             'http://127.0.0.1:5645/snaplocal/archive/png/icon')

    def test_cached_asset_without_network(self):
        self.server.cache.mkdir()
        path = '/archive/png/icon'
        key = hashlib.sha256(path.encode()).hexdigest()
        (self.server.cache / (key + '.asset')).write_bytes(b'image')
        with self.request(path) as response:
            self.assertEqual(response.read(), b'image')

    def test_unlock_serves_catalog_archive(self):
        uid = '12345678901234567'
        self.catalog.write_text(json.dumps({'unlocks': {uid: {
            'lens_id': uid, 'asset': 'lens.bin', 'signature': 'fixture-signature',
        }}}))
        with self.request('/vc/v1/explorer/unlock?uid=' + uid) as response:
            record = json.load(response)
        self.assertEqual(record, {'lens_id': uid, 'signature': 'fixture-signature',
                                  'lens_url': self.url + '/assets/lens.bin'})
        with urllib.request.urlopen(record['lens_url'], timeout=3) as response:
            self.assertEqual(response.read(), b'archived lens')
