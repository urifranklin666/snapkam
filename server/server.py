#!/usr/bin/env python3
"""Loopback preservation API for explicitly supplied archived lens metadata/assets."""
import argparse
import hashlib
import urllib.request
import urllib.error
import tempfile
import os
import json
import mimetypes
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, quote, unquote, urlsplit


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


class Handler(BaseHTTPRequestHandler):
    def local_urls(self, value):
        if isinstance(value, dict):
            return {key: self.local_urls(item) for key, item in value.items()}
        if isinstance(value, list):
            return [self.local_urls(item) for item in value]
        if isinstance(value, str) and value.startswith('https://snap-storage.jaku.tv/'):
            return 'http://127.0.0.1:5645/snaplocal/archive/' + value[len('https://snap-storage.jaku.tv/'):]
        return value

    def reply(self, value, status=200):
        payload = json.dumps(self.local_urls(value)).encode()
        self.send_response(status)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def do_GET(self):
        self.dispatch()

    def do_POST(self):
        self.dispatch()

    def dispatch(self):
        try:
            length = int(self.headers.get('Content-Length', '0'))
            if not 0 <= length <= 1024 * 1024:
                return self.reply({'error': 'body too large'}, 413)
            body = json.loads(self.rfile.read(length)) if length else {}
            if not isinstance(body, dict):
                raise ValueError('object required')
            parsed = urlsplit(self.path)
            path = parsed.path.removeprefix('/snaplocal')
            query = parse_qs(parsed.query)
            catalog = json.loads(self.server.catalog.read_text())
            lenses = catalog.get('lenses', [])
            if path == '/health':
                return self.reply({'status': 'ok', 'lenses': len(lenses)})
            if path.startswith('/archive/'):
                key = hashlib.sha256(path.encode()).hexdigest()
                asset = self.server.cache / (key + '.asset')
                asset.parent.mkdir(parents=True, exist_ok=True)
                if not asset.is_file():
                    if not self.server.relay:
                        return self.reply({'error': 'asset not cached'}, 404)
                    remote = 'https://snap-storage.jaku.tv/' + path[len('/archive/'):]
                    temporary = None
                    try:
                        request = urllib.request.Request(remote, headers={'User-Agent': 'SnapCamera/1.21.0.0'})
                        with urllib.request.build_opener(NoRedirect).open(request, timeout=30) as response:
                            with tempfile.NamedTemporaryFile(dir=self.server.cache, delete=False) as output:
                                temporary = output.name
                                total = 0
                                while chunk := response.read(65536):
                                    total += len(chunk)
                                    if total > 256 * 1024 * 1024:
                                        raise ValueError('asset too large')
                                    output.write(chunk)
                        os.replace(temporary, asset)
                    except (OSError, ValueError, urllib.error.URLError):
                        if temporary:
                            Path(temporary).unlink(missing_ok=True)
                        return self.reply({'error': 'archive asset unavailable'}, 502)
                self.send_response(200)
                self.send_header('Content-Type', mimetypes.guess_type(path)[0] or 'application/octet-stream')
                self.send_header('Content-Length', str(asset.stat().st_size))
                self.end_headers()
                with asset.open('rb') as source:
                    while chunk := source.read(65536):
                        self.wfile.write(chunk)
                return
            if path.startswith('/assets/'):
                asset = (self.server.assets / unquote(path[8:])).resolve()
                if not asset.is_relative_to(self.server.assets) or not asset.is_file():
                    return self.reply({'error': 'asset not found'}, 404)
                self.send_response(200)
                self.send_header('Content-Type', mimetypes.guess_type(asset.name)[0] or 'application/octet-stream')
                self.send_header('Content-Length', str(asset.stat().st_size))
                self.end_headers()
                with asset.open('rb') as source:
                    while chunk := source.read(65536):
                        self.wfile.write(chunk)
                return
            base = '/vc/v1'
            uid = query.get('uid', [''])[0]
            if self.command == 'GET' and path == base + '/explorer/unlock' and uid:
                record = catalog.get('unlocks', {}).get(uid)
                if record:
                    filename = record.get('asset')
                    if not isinstance(filename, str) or Path(filename).name != filename:
                        return self.reply({'error': 'invalid local Lens asset'}, 400)
                    asset = (self.server.assets / filename).resolve()
                    if not asset.is_relative_to(self.server.assets) or not asset.is_file():
                        return self.reply({'error': 'local Lens asset unavailable'}, 404)
                    result = {key: value for key, value in record.items() if key != 'asset'}
                    result['lens_url'] = (f'http://127.0.0.1:{self.server.server_port}/snaplocal/assets/'
                                          + quote(filename, safe=''))
                    return self.reply(result)
            if (self.server.relay or self.server.cache.is_dir()) and (path == base or path.startswith(base + '/')):
                remote_path = path + ('?' + parsed.query if parsed.query else '')
                payload = json.dumps(body).encode() if self.command == 'POST' else None
                key = hashlib.sha256(self.command.encode() + remote_path.encode() + (payload or b'')).hexdigest()
                cache = self.server.cache / (key + '.json')
                try:
                    if not self.server.relay:
                        raise OSError('offline')
                    request = urllib.request.Request('https://snapchatreverse.jaku.tv' + remote_path,
                        data=payload, method=self.command, headers={
                            'User-Agent': 'SnapCamera/1.21.0.0 (Windows 11 Version 2009)',
                            'X-Installation-Id': 'default', 'Origin': 'https://localhost/',
                            'Content-Type': 'application/json'})
                    with urllib.request.build_opener(NoRedirect).open(request, timeout=15) as response:
                        data = response.read(8 * 1024 * 1024 + 1)
                        if len(data) > 8 * 1024 * 1024:
                            raise ValueError('upstream response too large')
                        value = json.loads(data)
                    with tempfile.NamedTemporaryFile(dir=self.server.cache, delete=False) as output:
                        output.write(data)
                        temporary = output.name
                    os.replace(temporary, cache)
                    return self.reply(value)
                except (OSError, ValueError, urllib.error.URLError):
                    if cache.is_file():
                        return self.reply(json.loads(cache.read_bytes()))
                    # Explicit local catalog remains available when upstream is offline.

            if path in (base, base + '/reporting/lens', base + '/update/latest'):
                return self.reply({})
            if path == base + '/explorer/categories':
                return self.reply({'items': catalog.get('categories', [])})
            if path == base + '/explorer/scheduled':
                return self.reply({'lenses': lenses[:32]})
            if path == base + '/explorer/search':
                term = str(body.get('query', query.get('query', [''])[0])).casefold()
                lenses = [lens for lens in lenses if term in str(lens.get('lens_name', '')).casefold()
                          or term == str(lens.get('unlockable_id'))]
            elif path == base + '/explorer/lenses':
                ids = body.get('lenses', query.get('lenses', []))
                if not isinstance(ids, list):
                    raise ValueError('lenses must be a list')
                lenses = [lens for lens in lenses if str(lens.get('unlockable_id')) in map(str, ids)]
            elif path == base + '/explorer/category/lenses':
                category = query.get('category_id', query.get('category', ['']))[0]
                ids = catalog.get('category_lenses', {}).get(category, [])
                lenses = [lens for lens in lenses if str(lens.get('unlockable_id')) in map(str, ids)]
            elif path in (base + '/explorer/deeplink_search', base + '/explorer/unlock'):
                link = body.get('deeplink', query.get('url', [''])[0])
                lenses = [lens for lens in lenses if link and lens.get('deeplink') == link]
            elif path != base + '/explorer/top':
                return self.reply({'error': 'unknown endpoint'}, 404)
            offset = max(0, int(query.get('offset', ['0'])[0]))
            limit = max(0, min(1000, int(query.get('limit', ['32'])[0])))
            self.reply({'lenses': lenses[offset:offset + limit]})
        except (ValueError, TypeError) as error:
            self.reply({'error': str(error)}, 400)
        except OSError:
            self.reply({'error': 'catalog unavailable'}, 503)


def make_server(catalog, assets, port=5645, relay=False, cache=None):
    server = ThreadingHTTPServer(('127.0.0.1', port), Handler)
    server.relay = relay
    server.cache = Path(cache or Path(catalog).parent / 'cache').resolve()
    if relay:
        server.cache.mkdir(parents=True, exist_ok=True)
    server.catalog = Path(catalog).resolve()
    server.assets = Path(assets).resolve()
    return server


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--catalog', type=Path, default=Path(__file__).with_name('catalog.json'))
    parser.add_argument('--assets', type=Path, default=Path(__file__).with_name('assets'))
    parser.add_argument('--offline', action='store_true', help='Use only the local catalog')
    args = parser.parse_args()
    with make_server(args.catalog, args.assets, relay=not args.offline) as server:
        print('Preservation API listening on http://127.0.0.1:5645', flush=True)
        server.serve_forever()
