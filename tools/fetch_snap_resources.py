#!/usr/bin/env python3
"""Fetch the face model, and Snap's resource folder where the program has none.

The installed SnapKam carries its own resource folder, so on a computer
without Snap Camera nothing of Snap's is needed. The dlib 68-point face model
is not shipped (its training data's licence excludes commercial use); this
fetches it and checks its published checksums. Where the program has no own
resources, this also finds the original Snap Camera 1.21.0 installer in a
public archive (the Internet Archive, and any mirror listed in
tools/snap-sources.txt), checks that it is that exact file (the MD5 setup.sh
also checks), takes CoreResources.bundle out of it with innoextract and
deletes the rest.

    python3 tools/fetch_snap_resources.py --runtime DIR [--no-snap-bundle] [--innoextract PATH]

Everything lands under DIR (app/CoreResources.bundle, face-deps/), and parts
already there are kept. A failure leaves nothing half-written. The app reads
the output, one line per event:

    progress <installer|extract|face-model|face-model-only> <done> <total>
    error <text>
    done
"""
import argparse
import bz2
import hashlib
import http.client
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request
import uuid

INSTALLER_MD5 = 'ec0816368314db8a35ddf06784ffadfe'  # Snap Camera 1.21.0, as setup.sh checks
DLIB_BZ2_SHA256 = '7d6637b8f34ddb0c1363e09a4628acb34314019ec3566fd66b80c04dda6980f5'
DLIB_DAT_SHA256 = 'fbdc2cb80eb9aa7a758672cbfdda32ba6300efe9b6e6c7a299ff7e736b11b92f'
FACE_MODEL_NAME = 'shape_predictor_68_face_landmarks.dat'
REQUIRED = ('scenarium', 'Landmarks', 'Candide', 'TrackingData/Mesh_V3')

SEARCH_URL = 'https://archive.org/advancedsearch.php'
METADATA_URL = 'https://archive.org/metadata/{id}'
DOWNLOAD_URL = 'https://archive.org/download/{id}/{name}'
DLIB_URL = 'https://dlib.net/files/shape_predictor_68_face_landmarks.dat.bz2'
SEARCH_QUERY = '"snap camera" AND mediatype:(software)'
SOURCES = Path(__file__).resolve().with_name('snap-sources.txt')

HEADERS = {'User-Agent': 'SnapKam resource download'}
CHUNK = 1 << 20


class FetchError(Exception):
    """Something could not be fetched or unpacked; the text is for the user."""


class ChecksumError(FetchError):
    """A file arrived but is not the one expected."""


def get_json(url):
    try:
        with urllib.request.urlopen(urllib.request.Request(url, headers=HEADERS), timeout=30) as response:
            return json.loads(response.read(16 << 20))
    except (urllib.error.URLError, http.client.HTTPException, OSError, ValueError) as error:
        raise FetchError(f'Could not read {url}: {error}') from error


def find_installer_candidates(search_url, metadata_url, download_url, sources=None):
    """Download URLs that should give the Snap Camera 1.21.0 installer, best first.

    Mirrors listed in `sources` (one URL a line, # for comments) come first;
    then every Internet Archive file whose recorded MD5 is the installer's."""
    urls = []
    if sources and Path(sources).is_file():
        for line in Path(sources).read_text(encoding='utf-8').splitlines():
            line = line.strip()
            if line and not line.startswith('#') and line not in urls:
                urls.append(line)
    query = urllib.parse.urlencode({'q': SEARCH_QUERY, 'fl[]': 'identifier', 'rows': '50', 'output': 'json'})
    try:
        docs = get_json(f'{search_url}?{query}')['response']['docs']
    except (FetchError, KeyError, TypeError):
        docs = []
    for doc in docs if isinstance(docs, list) else []:
        item = doc.get('identifier') if isinstance(doc, dict) else None
        if not isinstance(item, str):
            continue
        try:
            files = get_json(metadata_url.format(id=urllib.parse.quote(item, safe='')))['files']
        except (FetchError, KeyError, TypeError):
            continue
        for entry in files if isinstance(files, list) else []:
            if isinstance(entry, dict) and entry.get('md5') == INSTALLER_MD5 and isinstance(entry.get('name'), str):
                url = download_url.format(id=urllib.parse.quote(item, safe=''), name=urllib.parse.quote(entry['name']))
                if url not in urls:
                    urls.append(url)
    return urls


def download(url, target, expected_md5=None, expected_sha256=None, report=None, attempts=2):
    """Downloads `url` to `target`, trying again once if the connection fails.

    The file is written beside `target` and moved into place only when it is
    complete and its checksums match; otherwise nothing is left behind."""
    target = Path(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    part = target.with_name(target.name + '.part')
    last = None
    for _ in range(attempts):
        md5, sha256, done = hashlib.md5(), hashlib.sha256(), 0
        try:
            request = urllib.request.Request(url, headers=HEADERS)
            with urllib.request.urlopen(request, timeout=60) as response, open(part, 'wb') as out:
                total = int(response.headers.get('Content-Length') or 0)
                while True:
                    chunk = response.read(CHUNK)
                    if not chunk:
                        break
                    out.write(chunk)
                    md5.update(chunk)
                    sha256.update(chunk)
                    done += len(chunk)
                    if report:
                        report(done, total)
            if total and done != total:
                raise http.client.IncompleteRead(b'', total - done)
            break
        except (urllib.error.URLError, http.client.HTTPException, OSError, ValueError) as error:
            last = error
            part.unlink(missing_ok=True)
    else:
        raise FetchError(f'Could not download {url}: {last}')
    if (expected_md5 and md5.hexdigest() != expected_md5) or (expected_sha256 and sha256.hexdigest() != expected_sha256):
        part.unlink(missing_ok=True)
        raise ChecksumError(f'{url} is not the expected file.')
    os.replace(part, target)


def _tidy(folder):
    """Removes `folder` if it is empty."""
    try:
        folder.rmdir()
    except OSError:
        pass


def has_core_resources(runtime):
    bundle = Path(runtime) / 'app' / 'CoreResources.bundle'
    return all((bundle / part).is_dir() for part in REQUIRED)


def extract_core_resources(installer, runtime, innoextract):
    """Takes CoreResources.bundle out of the installer into RUNTIME/app.

    `innoextract` is its path, or a command as a list. Refuses an incomplete
    bundle and anything that would land outside the unpacking folder."""
    runtime = Path(runtime)
    work = runtime / '.download'
    work.mkdir(parents=True, exist_ok=True)
    # Not tempfile.mkdtemp: on Windows its folder lets in only SYSTEM,
    # Administrators and its owner, and the bundle unpacked inside keeps that.
    # SnapKam started as administrator owns its files as the Administrators
    # group, so the user could not open the bundle. A plain folder takes the
    # runtime folder's permissions.
    scratch = work / f'extract-{uuid.uuid4().hex}'
    scratch.mkdir()
    command = list(innoextract) if isinstance(innoextract, (list, tuple)) else [str(innoextract)]
    try:
        try:
            # A bare name: innoextract's Windows build splits --include only at
            # backslashes, so 'app/CoreResources.bundle' would match nothing.
            done = subprocess.run(command + ['--silent', '--include', 'CoreResources.bundle',
                                             '--output-dir', str(scratch), str(installer)],
                                  capture_output=True, text=True, errors='replace', timeout=600)
        except (OSError, subprocess.TimeoutExpired) as error:
            raise FetchError(f'Could not run innoextract: {error}') from error
        if done.returncode != 0:
            raise FetchError('innoextract could not unpack the installer: ' + (done.stderr.strip() or done.stdout.strip()))
        inside = scratch.resolve()
        for path in scratch.rglob('*'):
            if path.is_symlink() or not path.resolve().is_relative_to(inside):
                raise FetchError('The installer holds a file outside its own folder.')
        bundle = scratch / 'app' / 'CoreResources.bundle'
        missing = [part for part in REQUIRED if not (bundle / part).is_dir()]
        if missing:
            raise FetchError('The installer has no ' + ', '.join(missing) + ' in CoreResources.bundle.')
        target = runtime / 'app' / 'CoreResources.bundle'
        target.parent.mkdir(parents=True, exist_ok=True)
        old = target.with_name('CoreResources.bundle.old')
        shutil.rmtree(old, ignore_errors=True)
        if target.exists():
            target.rename(old)
        os.replace(bundle, target)
        shutil.rmtree(old, ignore_errors=True)
        return target
    finally:
        shutil.rmtree(scratch, ignore_errors=True)
        _tidy(work)


def fetch_face_model(url, runtime, report=None):
    """Downloads dlib's 68-point model into RUNTIME/face-deps, checked before and after unpacking."""
    runtime = Path(runtime)
    work = runtime / '.download'
    packed = work / (FACE_MODEL_NAME + '.bz2')
    target = runtime / 'face-deps' / FACE_MODEL_NAME
    part = target.with_name(target.name + '.part')
    try:
        download(url, packed, expected_sha256=DLIB_BZ2_SHA256, report=report)
        target.parent.mkdir(parents=True, exist_ok=True)
        sha256 = hashlib.sha256()
        try:
            with bz2.open(packed) as source, open(part, 'wb') as out:
                while chunk := source.read(CHUNK):
                    out.write(chunk)
                    sha256.update(chunk)
        except (OSError, EOFError) as error:
            raise FetchError(f'Could not unpack the face model: {error}') from error
        if sha256.hexdigest() != DLIB_DAT_SHA256:
            raise ChecksumError('The unpacked face model is not the expected file.')
        os.replace(part, target)
        return target
    finally:
        part.unlink(missing_ok=True)
        packed.unlink(missing_ok=True)
        _tidy(work)


def _progress(step):
    """A report function that prints `progress STEP done total` at most once a percent."""
    shown = [-1]

    def report(done, total):
        percent = done * 100 // total if total else -1
        if percent != shown[0] or not total:
            shown[0] = percent
            print(f'progress {step} {done} {total}', flush=True)
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--runtime', required=True, help='Where SnapKam keeps its files')
    parser.add_argument('--no-snap-bundle', action='store_true',
                        help='fetch only the face model: the program has its own resources')
    parser.add_argument('--innoextract', default=shutil.which('innoextract') or 'innoextract')
    parser.add_argument('--innoextract-python', help=argparse.SUPPRESS)  # tests: run a Python stand-in
    parser.add_argument('--sources', default=str(SOURCES), help='Mirror URLs of the installer, one a line')
    parser.add_argument('--search-url', default=SEARCH_URL)
    parser.add_argument('--metadata-url', default=METADATA_URL)
    parser.add_argument('--download-url', default=DOWNLOAD_URL)
    parser.add_argument('--dlib-url', default=DLIB_URL)
    args = parser.parse_args(argv)
    runtime = Path(args.runtime)
    innoextract = ([args.innoextract_python] if args.innoextract_python else []) + [args.innoextract]
    try:
        if not args.no_snap_bundle and not has_core_resources(runtime):
            candidates = find_installer_candidates(args.search_url, args.metadata_url, args.download_url, args.sources)
            if not candidates:
                raise FetchError('Could not find the Snap Camera 1.21.0 installer in the public archive. Try again later.')
            installer = runtime / '.download' / 'Snap_Camera_1.21.0.exe'
            last = None
            for url in candidates:
                try:
                    download(url, installer, expected_md5=INSTALLER_MD5, report=_progress('installer'))
                    break
                except FetchError as error:
                    last = error
            else:
                raise FetchError(f'Could not download the Snap Camera 1.21.0 installer. {last}')
            print('progress extract 0 1', flush=True)
            extract_core_resources(installer, runtime, innoextract)
            print('progress extract 1 1', flush=True)
        if not (runtime / 'face-deps' / FACE_MODEL_NAME).is_file():
            step = 'face-model-only' if args.no_snap_bundle else 'face-model'
            fetch_face_model(args.dlib_url, runtime, report=_progress(step))
    except FetchError as error:
        print('error ' + ' '.join(str(error).split()), flush=True)
        return 1
    finally:
        shutil.rmtree(runtime / '.download', ignore_errors=True)
    print('done', flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
