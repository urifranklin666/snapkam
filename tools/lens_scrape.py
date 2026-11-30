#!/usr/bin/env python3
"""Find Lenses on archived copies of lens.snapchat.com and import chosen ones.

Snapchat's live Lens pages no longer say where a Lens's package is. Copies of
those pages kept by the Internet Archive's Wayback Machine (2021 to early
2023) do: each names the Lens, its creator, and a signed package on Snap's
content network. This tool works in steps, each of which can be stopped and
run again; it picks up where it left off.

    python3 tools/lens_scrape.py index [--pages 0-85]
        List the archived Lens pages (one request per index page) into
        runtime/lens-index/pages.tsv.

    python3 tools/lens_scrape.py describe [--limit 200]
        Read that many not-yet-read archived pages and note each Lens's name,
        creator and whether a package is named, in runtime/lens-index/lenses.jsonl.

    python3 tools/lens_scrape.py search TEXT [--all]
        Lenses already described whose name or creator contains TEXT and whose
        page names a package. --all lists the others too; those cannot be
        imported (their pages never said where the package is).

    python3 tools/lens_scrape.py list
        Write every importable Lens described so far, by name, with its creator
        and code, to runtime/lens-index/lenses.txt. "describe" does this itself
        each time it finishes.

    python3 tools/lens_scrape.py import CODE [CODE ...]
        Import those Lenses (by the 32-character code in their link) into the
        local catalog with the app's own importer.

Requests are spaced out (--pause seconds, default 1.5): the archive is a
shared public service. Everything is kept under runtime/ (ignored, local).
"""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'runtime/lens-index'
NATIVE = ROOT / 'native/build/snapkam'
CDX = 'https://web.archive.org/cdx/search/cdx'
AGENT = 'lens-index/1.0'
CODE = re.compile(r'\A[0-9a-f]{32}\Z')
# An archived "not found" page is about 4 kB compressed; a Lens page is 8 kB or more.
SMALLEST_LENS_PAGE = 6000


def lens_code(url):
    """The 32-character Lens code in an archived URL, or None when it is not a Lens page."""
    parts = urllib.parse.urlsplit(url)
    if parts.hostname != 'lens.snapchat.com':
        return None
    segments = [segment for segment in parts.path.split('/') if segment]
    if len(segments) != 1:
        return None
    code = segments[0].lower()
    return code if CODE.match(code) else None


def index_rows(text):
    """(code, timestamp, length) for each Lens page in a CDX reply of 'timestamp original length' lines."""
    rows = []
    for line in text.splitlines():
        fields = line.split()
        if len(fields) != 3 or not fields[0].isdigit() or len(fields[0]) != 14 or not fields[2].isdigit():
            continue
        code = lens_code(fields[1])
        if code:
            rows.append((code, fields[0], int(fields[2])))
    return rows


def best_captures(rows):
    """One capture per Lens: the largest page, the latest among equals."""
    best = {}
    for code, timestamp, length in rows:
        if code not in best or (length, timestamp) > (best[code][1], best[code][0]):
            best[code] = (timestamp, length)
    return best


def page_info(html, code):
    """What an archived Lens page says about its Lens, or None when it is not that Lens's page."""
    match = re.search(r'<script\b[^>]*\bid="__NEXT_DATA__"[^>]*>(.*?)</script>', html, re.S)
    if not match:
        return None
    try:
        info = json.loads(match.group(1))['props']['pageProps']['lensDisplayInfo']
    except (ValueError, KeyError, TypeError):
        return None
    if not isinstance(info, dict) or str(info.get('scannableUuid', '')).lower() != code:
        return None
    resource = info.get('lensResource') if isinstance(info.get('lensResource'), dict) else {}
    link = str(resource.get('archiveLink', ''))
    host = urllib.parse.urlsplit(link).hostname
    package = (link.startswith('https://') and host in ('bolt-gcdn.sc-cdn.net', 'lens-storage.storage.googleapis.com')
               and bool(resource.get('signature')) and bool(re.fullmatch(r'[0-9A-Fa-f]{64}', str(resource.get('checkSum', '')))))
    return {'code': code, 'name': str(info.get('lensName', ''))[:200], 'creator': str(info.get('lensCreatorDisplayName', ''))[:200],
            'id': str(info.get('lensId', ''))[:24], 'package': package, 'updated': resource.get('lastUpdated')}


def fetch(url, timeout=60, waits=(30, 90, 240)):
    """The page at `url`. A busy archive (429, 502, 503, 504) is given time and asked again, three times."""
    for wait in tuple(waits) + (None,):
        request = urllib.request.Request(url, headers={'User-Agent': AGENT})
        try:
            with urllib.request.urlopen(request, timeout=timeout) as reply:
                return reply.read(8 * 1024 * 1024).decode('utf-8', 'replace')
        except urllib.error.HTTPError as error:
            if error.code not in (429, 502, 503, 504) or wait is None:
                raise
            time.sleep(wait)


def read_pages():
    rows = []
    path = OUT / 'pages.tsv'
    if path.exists():
        for line in path.read_text().splitlines():
            fields = line.split('\t')
            if len(fields) == 3 and CODE.match(fields[0]):
                rows.append((fields[0], fields[1], int(fields[2])))
    return rows


def read_described():
    described = {}
    path = OUT / 'lenses.jsonl'
    if path.exists():
        for line in path.read_text().splitlines():
            try:
                entry = json.loads(line)
            except ValueError:
                continue
            described[entry.get('code')] = entry
    return described


def command_index(args):
    OUT.mkdir(parents=True, exist_ok=True)
    first, _, last = args.pages.partition('-')
    done_path = OUT / 'index-pages-done.txt'
    done = set(done_path.read_text().split()) if done_path.exists() else set()
    for page in range(int(first), int(last or first) + 1):
        if str(page) in done:
            continue
        query = urllib.parse.urlencode([('url', 'lens.snapchat.com/'), ('matchType', 'prefix'), ('filter', 'statuscode:200'),
                                        ('filter', 'mimetype:text/html'), ('fl', 'timestamp,original,length'), ('page', page)])
        try:
            rows = index_rows(fetch(CDX + '?' + query, timeout=180))
        except OSError as error:
            print(f'index page {page}: {error}; stopping (run again to go on)')
            return 1
        with (OUT / 'pages.tsv').open('a') as out:
            for code, (timestamp, length) in sorted(best_captures(rows).items()):
                out.write(f'{code}\t{timestamp}\t{length}\n')
        with done_path.open('a') as out:
            out.write(f'{page}\n')
        print(f'index page {page}: {len(rows)} captures', flush=True)
        time.sleep(args.pause)
    best = best_captures(read_pages())
    likely = sum(1 for _, length in best.values() if length >= SMALLEST_LENS_PAGE)
    print(f'{len(best)} Lens codes listed, {likely} with a page large enough to be a Lens page')
    return 0


def name_list(described):
    """The importable Lenses as lines of text: name, creator, code; sorted by name."""
    rows = sorted(((e.get('name', '').strip() or '(no name)', e.get('creator', '').strip(), e['code'])
                   for e in described.values() if e.get('package') and CODE.match(str(e.get('code', '')))),
                  key=lambda row: (row[0].lower(), row[1].lower(), row[2]))
    wide = min(40, max([len(row[0]) for row in rows] + [4]))
    by = min(28, max([len(row[1]) for row in rows] + [7]))
    lines = [f"{'NAME'.ljust(wide)}  {'CREATOR'.ljust(by)}  CODE (for: lens_scrape.py import CODE)"]
    lines += [f'{row[0][:wide].ljust(wide)}  {row[1][:by].ljust(by)}  {row[2]}' for row in rows]
    return lines


def write_list():
    lines = name_list(read_described())
    path = OUT / 'lenses.txt'
    OUT.mkdir(parents=True, exist_ok=True)
    path.write_text('\n'.join(lines) + '\n')
    return path, len(lines) - 1


def command_list(args):
    path, count = write_list()
    print(f'{count} importable Lenses listed in {path}')
    return 0


def command_describe(args):
    best = best_captures(read_pages())
    if not best:
        print('Nothing listed yet: run "index" first.')
        return 1
    described = read_described()
    todo = [(code, timestamp) for code, (timestamp, length) in sorted(best.items())
            if code not in described and length >= SMALLEST_LENS_PAGE][:args.limit]
    found = 0
    with (OUT / 'lenses.jsonl').open('a') as out:
        for number, (code, timestamp) in enumerate(todo, 1):
            try:
                info = page_info(fetch(f'https://web.archive.org/web/{timestamp}id_/https://lens.snapchat.com/{code}'), code)
            except urllib.error.HTTPError as error:
                # A capture the archive lists but cannot replay (some were taken with a share
                # link's extra parameters) is noted as unreadable; anything else may be the
                # archive asking for a pause, so the run stops there.
                if error.code != 404:
                    print(f'{code}: {error}; stopping (run again to go on)')
                    break
                info = None
            except OSError as error:
                print(f'{code}: {error}; stopping (run again to go on)')
                break
            entry = info or {'code': code, 'name': '', 'creator': '', 'id': '', 'package': False, 'updated': None}
            entry['capture'] = timestamp
            out.write(json.dumps(entry) + '\n')
            out.flush()
            found += bool(entry['package'])
            if entry['package']:
                print(f"  {entry['name']}  (by {entry['creator']})", flush=True)
            if number % 20 == 0:
                print(f'{number} of {len(todo)} read, {found} with a package', flush=True)
            time.sleep(args.pause)
    total = read_described()
    print(f'{len(total)} described in all, {sum(1 for e in total.values() if e.get("package"))} with a package; '
          f'{sum(1 for c, (_, n) in best.items() if c not in total and n >= SMALLEST_LENS_PAGE)} left to read')
    path, count = write_list()
    print(f'The list of {count} importable Lenses is in {path}')
    return 0


def command_search(args):
    needle = args.text.lower()
    hits = [e for e in read_described().values() if needle in (e.get('name', '') + ' ' + e.get('creator', '')).lower()]
    without = sum(1 for e in hits if not e.get('package'))
    if not args.all:
        hits = [e for e in hits if e.get('package')]
    for entry in sorted(hits, key=lambda e: e.get('name', '').lower()):
        print(f"{entry['code']}  {'package' if entry.get('package') else 'no package'}  {entry.get('name', '')}  (by {entry.get('creator', '')})")
    print(f'{len(hits)} found' + (f'; {without} more have no package and cannot be imported (--all lists them)' if without and not args.all else ''))
    return 0


def command_import(args):
    failed = 0
    for code in args.codes:
        code = code.lower()
        if not CODE.match(code):
            print(f'{code}: not a 32-character Lens code')
            failed += 1
            continue
        done = subprocess.run([str(NATIVE), '--import-to-catalog', f'https://www.snapchat.com/lens/{code}'],
                              capture_output=True, text=True, errors='replace', timeout=600)
        print(f'{code}: {(done.stdout + done.stderr).strip().splitlines()[-1] if (done.stdout + done.stderr).strip() else "no answer"}', flush=True)
        failed += done.returncode != 0
        time.sleep(args.pause)
    return 1 if failed else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--pause', type=float, default=1.5, help='seconds between requests')
    commands = parser.add_subparsers(dest='command', required=True)
    index = commands.add_parser('index')
    index.add_argument('--pages', default='0-85')
    describe = commands.add_parser('describe')
    describe.add_argument('--limit', type=int, default=200)
    search = commands.add_parser('search')
    search.add_argument('text')
    search.add_argument('--all', action='store_true', help='also list Lenses whose page names no package')
    commands.add_parser('list')
    importer = commands.add_parser('import')
    importer.add_argument('codes', nargs='+')
    args = parser.parse_args()
    return {'index': command_index, 'describe': command_describe, 'search': command_search, 'list': command_list, 'import': command_import}[args.command](args)


if __name__ == '__main__':
    sys.exit(main())
