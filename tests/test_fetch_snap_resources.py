import bz2
import contextlib
import hashlib
import io
import json
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest
import urllib.parse
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from unittest import mock

from tools import fetch_snap_resources as fetch

INSTALLER = b'not really an installer, but it stands in for one' * 2000
FACE_MODEL = b'face model bytes' * 500

# Stands in for innoextract: writes the files of a small installer that --include
# matches into --output-dir (leaving out the bundle folders named in LEAVE_OUT).
# Inno Setup stores paths with backslashes, and the Windows build of innoextract
# that SnapKam ships splits --include only at backslashes, so a filter written
# with '/' matches nothing and innoextract still succeeds. A bare name matches
# any part of a path, as with innoextract on every platform.
STUB_INNOEXTRACT = r'''
import os, sys
out = sys.argv[sys.argv.index('--output-dir') + 1]
include = sys.argv[sys.argv.index('--include') + 1].lower().split('\\')
leave_out = os.environ.get('LEAVE_OUT', '').split(',')
listing = ['app\\Snap Camera.exe', 'app\\driver\\installer.exe']
listing += ['app\\CoreResources.bundle\\' + part.replace('/', '\\') + '\\x'
            for part in ('scenarium', 'Landmarks', 'Candide', 'TrackingData/Mesh_V3') if part not in leave_out]
for path in listing:
    parts = path.lower().split('\\')
    if any(parts[i:i + len(include)] == include for i in range(len(parts))):
        target = os.path.join(out, *path.split('\\'))
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(target, 'w') as f:
            f.write('x')
'''


class Archive(BaseHTTPRequestHandler):
    """A tiny Internet Archive: search, metadata and downloads, from `files`."""
    files = {}
    items = {}
    drop_first = set()
    dropped = set()

    def log_message(self, *args):
        pass

    def send(self, body, kind='application/octet-stream', length=None):
        self.send_response(200)
        self.send_header('Content-Type', kind)
        self.send_header('Content-Length', str(len(body) if length is None else length))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        if url.path == '/search':
            docs = [{'identifier': name} for name in self.items]
            self.send(json.dumps({'response': {'docs': docs}}).encode(), 'application/json')
        elif url.path.startswith('/metadata/'):
            item = urllib.parse.unquote(url.path[len('/metadata/'):])
            listed = [{'name': name, 'md5': hashlib.md5(self.files[f'{item}/{name}']).hexdigest()}
                      for name in self.items.get(item, [])]
            self.send(json.dumps({'files': listed}).encode(), 'application/json')
        elif url.path.startswith('/download/'):
            key = urllib.parse.unquote(url.path[len('/download/'):])
            body = self.files.get(key)
            if body is None:
                self.send_error(404)
            elif key in self.drop_first and key not in self.dropped:
                self.dropped.add(key)
                # Promise the whole file, send half, hang up.
                self.send(body[:len(body) // 2], length=len(body))
                self.close_connection = True
            else:
                self.send(body)
        else:
            self.send_error(404)


class FetchTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        Archive.files = {
            'snap-camera/Snap_Camera_1.21.0.exe': INSTALLER,
            'other-item/Snap Camera Old.exe': b'an older installer',
            'dlib/shape.dat.bz2': bz2.compress(FACE_MODEL),
        }
        Archive.items = {'other-item': ['Snap Camera Old.exe'], 'snap-camera': ['Snap_Camera_1.21.0.exe']}
        Archive.drop_first = set()
        Archive.dropped = set()
        self.server = ThreadingHTTPServer(('127.0.0.1', 0), Archive)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        base = f'http://127.0.0.1:{self.server.server_port}'
        self.search = base + '/search'
        self.metadata = base + '/metadata/{id}'
        self.download_url = base + '/download/{id}/{name}'
        self.dlib = base + '/download/dlib/shape.dat.bz2'
        stub = self.root / 'innoextract_stub.py'
        stub.write_text(STUB_INNOEXTRACT)
        self.innoextract = [sys.executable, str(stub)]
        patches = [
            mock.patch.object(fetch, 'INSTALLER_MD5', hashlib.md5(INSTALLER).hexdigest()),
            mock.patch.object(fetch, 'DLIB_BZ2_SHA256', hashlib.sha256(bz2.compress(FACE_MODEL)).hexdigest()),
            mock.patch.object(fetch, 'DLIB_DAT_SHA256', hashlib.sha256(FACE_MODEL).hexdigest()),
        ]
        for patch in patches:
            patch.start()
            self.addCleanup(patch.stop)

    def tearDown(self):
        self.server.shutdown()
        self.server.server_close()
        self.temp.cleanup()

    def leftovers(self, runtime):
        return [p for p in runtime.rglob('*') if p.name.endswith('.part') or '.download' in p.parts]

    def test_search_keeps_only_matching_md5(self):
        sources = self.root / 'snap-sources.txt'
        sources.write_text('# mirrors\nhttps://mirror.example/Snap_Camera_1.21.0.exe\n\n')
        found = fetch.find_installer_candidates(self.search, self.metadata, self.download_url, sources)
        self.assertEqual(found, ['https://mirror.example/Snap_Camera_1.21.0.exe',
                                 self.download_url.format(id='snap-camera', name='Snap_Camera_1.21.0.exe')])

    def test_md5_mismatch_leaves_nothing(self):
        runtime = self.root / 'runtime'
        target = runtime / '.download' / 'installer.exe'
        url = self.download_url.format(id='other-item', name=urllib.parse.quote('Snap Camera Old.exe'))
        with self.assertRaises(fetch.ChecksumError):
            fetch.download(url, target, expected_md5=fetch.INSTALLER_MD5)
        self.assertFalse(target.exists())
        self.assertEqual([p for p in runtime.rglob('*') if p.is_file()], [])

    def test_interrupted_download_retries(self):
        Archive.drop_first = {'snap-camera/Snap_Camera_1.21.0.exe'}
        target = self.root / 'runtime' / '.download' / 'installer.exe'
        seen = []
        fetch.download(self.download_url.format(id='snap-camera', name='Snap_Camera_1.21.0.exe'), target,
                       expected_md5=fetch.INSTALLER_MD5, report=lambda done, total: seen.append((done, total)))
        self.assertEqual(target.read_bytes(), INSTALLER)
        self.assertEqual(Archive.dropped, {'snap-camera/Snap_Camera_1.21.0.exe'})
        self.assertEqual(seen[-1], (len(INSTALLER), len(INSTALLER)))
        self.assertFalse(target.with_name(target.name + '.part').exists())

    def test_extract_moves_bundle_atomically(self):
        runtime = self.root / 'runtime'
        installer = self.root / 'installer.exe'
        installer.write_bytes(INSTALLER)
        bundle = fetch.extract_core_resources(installer, runtime, self.innoextract)
        self.assertEqual(bundle, runtime / 'app' / 'CoreResources.bundle')
        for part in ('scenarium', 'Landmarks', 'Candide', 'TrackingData/Mesh_V3'):
            self.assertTrue((bundle / part).is_dir(), part)
        self.assertEqual(self.leftovers(runtime), [])

    @unittest.skipUnless(sys.platform == 'win32', 'Windows permissions')
    def test_bundle_takes_the_runtime_folders_permissions(self):
        # A folder from tempfile.mkdtemp lets in only SYSTEM, Administrators and
        # its owner, and what is unpacked inside inherits that. SnapKam started as
        # administrator (the installer's "Open SnapKam") owns its files as the
        # Administrators group, so such a bundle would shut the user out. The
        # runtime folder is made here with a plain mkdir, as the user's own is.
        base = Path(tempfile.gettempdir()) / f'snapkam-test-{uuid.uuid4().hex}'
        base.mkdir()
        self.addCleanup(shutil.rmtree, base, ignore_errors=True)
        runtime = base / 'runtime'
        installer = self.root / 'installer.exe'
        installer.write_bytes(INSTALLER)
        bundle = fetch.extract_core_resources(installer, runtime, self.innoextract)
        plain = bundle.with_name('plain')
        plain.mkdir()
        self.assertEqual(self.permissions(bundle), self.permissions(plain))

    @staticmethod
    def permissions(path):
        listing = subprocess.run(['icacls', str(path)], capture_output=True, text=True, errors='replace', check=True).stdout
        return sorted(line.strip() for line in listing.replace(str(path), '').splitlines() if line.strip())

    def test_extract_refuses_incomplete_bundle(self):
        runtime = self.root / 'runtime'
        installer = self.root / 'installer.exe'
        installer.write_bytes(INSTALLER)
        with mock.patch.dict('os.environ', {'LEAVE_OUT': 'scenarium'}):
            with self.assertRaises(fetch.FetchError):
                fetch.extract_core_resources(installer, runtime, self.innoextract)
        self.assertFalse((runtime / 'app' / 'CoreResources.bundle').exists())
        self.assertEqual(self.leftovers(runtime), [])

    def test_face_model_checksums(self):
        runtime = self.root / 'runtime'
        model = fetch.fetch_face_model(self.dlib, runtime)
        self.assertEqual(model, runtime / 'face-deps' / 'shape_predictor_68_face_landmarks.dat')
        self.assertEqual(model.read_bytes(), FACE_MODEL)
        model.unlink()
        with mock.patch.object(fetch, 'DLIB_BZ2_SHA256', '0' * 64):
            with self.assertRaises(fetch.ChecksumError):
                fetch.fetch_face_model(self.dlib, runtime)
        self.assertFalse(model.exists())
        self.assertEqual(self.leftovers(runtime), [])

    def run_main(self, runtime, extra=()):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = fetch.main(['--runtime', str(runtime), '--search-url', self.search, '--metadata-url', self.metadata,
                               '--download-url', self.download_url, '--dlib-url', self.dlib,
                               '--innoextract', self.innoextract[1], '--innoextract-python', self.innoextract[0],
                               '--sources', str(self.root / 'no-sources.txt'), *extra])
        return code, out.getvalue().splitlines()

    def test_main_prints_protocol(self):
        runtime = self.root / 'runtime'
        code, lines = self.run_main(runtime)
        self.assertEqual(code, 0, lines)
        self.assertEqual(lines[-1], 'done')
        self.assertTrue(any(line.startswith('progress installer ') for line in lines))
        self.assertTrue(any(line.startswith('progress extract ') for line in lines))
        self.assertTrue(any(line.startswith('progress face-model ') for line in lines))
        self.assertTrue((runtime / 'app' / 'CoreResources.bundle' / 'scenarium').is_dir())
        self.assertTrue((runtime / 'face-deps' / 'shape_predictor_68_face_landmarks.dat').is_file())
        self.assertEqual(self.leftovers(runtime), [])

    def test_no_snap_bundle_fetches_only_the_face_model(self):
        runtime = self.root / 'runtime'
        code, lines = self.run_main(runtime, extra=['--no-snap-bundle'])
        self.assertEqual(code, 0, lines)
        self.assertEqual(lines[-1], 'done')
        self.assertFalse(any(line.startswith('progress installer ') or line.startswith('progress extract ') for line in lines))
        self.assertTrue(any(line.startswith('progress face-model-only ') for line in lines))
        self.assertFalse((runtime / 'app').exists(), 'nothing of Snap\'s is fetched')
        self.assertTrue((runtime / 'face-deps' / fetch.FACE_MODEL_NAME).is_file())
        self.assertEqual(self.leftovers(runtime), [])

    def test_main_reports_a_missing_installer(self):
        Archive.items = {'other-item': ['Snap Camera Old.exe']}
        runtime = self.root / 'runtime'
        code, lines = self.run_main(runtime)
        self.assertEqual(code, 1)
        self.assertTrue(lines[-1].startswith('error '), lines)
        self.assertFalse((runtime / 'app').exists())
        self.assertEqual(self.leftovers(runtime), [])

    def test_unicode_runtime_dir(self):
        runtime = self.root / 'José Ñ' / 'runtime'
        code, lines = self.run_main(runtime)
        self.assertEqual((code, lines[-1]), (0, 'done'), lines)
        self.assertTrue((runtime / 'app' / 'CoreResources.bundle' / 'Candide').is_dir())


if __name__ == '__main__':
    unittest.main()
