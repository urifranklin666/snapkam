#!/usr/bin/env python3
"""Say what kind of Lens each catalog Lens is, for the browser's categories.

Each Lens is drawn for a few frames by the native GPU engine on a sample
portrait, and what the engine reports having drawn becomes its kinds: a face
mask, 3D objects, a warp of the face, eye colour, pictures over the frame.
A Lens of which the engine skipped something is marked not complete. The
result goes to runtime/lens-tags.json (ignored, local), by Lens ID.

    python3 tools/lens_tags.py [--picture FACE.png] [--jobs N] [LENS_ID ...]
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
# The installed app (Windows) says where it keeps its files; a source tree keeps them in the tree.
RUNTIME = Path(os.environ.get('SNAPKAM_RUNTIME') or ROOT / 'runtime')
CATALOG = RUNTIME / 'ravenous-catalog'
OUT = RUNTIME / 'lens-tags.json'
NATIVE = Path(os.environ.get('SNAPKAM_BIN') or ROOT / 'native/build/snapkam')
FACE_MODEL = Path(os.environ.get('SNAPKAM_FACE_MODEL') or ROOT / 'native/build/face-deps/share/shape_predictor_68_face_landmarks.dat')
CORE_RESOURCES = Path(os.environ.get('SNAPKAM_CORE_RESOURCES') or ROOT / 'Snap Camera/CoreResources.bundle')

# A line of the engine's report that starts like this means the Lens has that kind.
KINDS = (
    ('face drawn:', 'mask'),
    ('mesh drawn:', '3d'),
    ('stretch drawn:', 'warp'),
    ('liquify drawn:', 'warp'),
    ('eye colour drawn:', 'eyes'),
    ('image drawn:', 'overlay'),
)
ORDER = ('mask', '3d', 'warp', 'eyes', 'overlay', 'filter')


def tags_from_report(report, exit_code):
    """The kinds named by an engine report, and whether the Lens drew completely.

    A Lens with nothing but full-frame effects is a 'filter'. Exit code 0 means
    everything was drawn, 3 that something was skipped; anything else that the
    Lens did not load, which gives no kinds.
    """
    if exit_code not in (0, 3):
        return {'tags': [], 'complete': False}
    found = set()
    effects = False
    for line in report.splitlines():
        line = line.strip()
        for start, kind in KINDS:
            if line.startswith(start):
                found.add(kind)
        effects = effects or line.startswith('drawn:')
    if not found and effects:
        found.add('filter')
    return {'tags': [kind for kind in ORDER if kind in found], 'complete': exit_code == 0}


def lens_assets(catalog):
    """(Lens ID, asset file name) for every catalog Lens that has an asset."""
    result = []
    for lens in catalog.get('lenses', []):
        lens_id = str(lens.get('unlockable_id', ''))
        asset = catalog.get('unlocks', {}).get(lens_id, {}).get('asset')
        if lens_id and asset and '/' not in asset:
            result.append((lens_id, asset))
    return result


def describe(lens_id, asset, picture, scratch):
    command = [str(NATIVE), '--gpu-post-effects', '--run-scripts', '--frames', '3', '--render-frame', str(picture),
               '--save-frame', str(Path(scratch) / f'{lens_id}.jpg'), '--lens-archive', str(CATALOG / 'assets' / asset),
               '--core-resources', str(CORE_RESOURCES), '--face-model', str(FACE_MODEL)]
    try:
        done = subprocess.run(command, capture_output=True, text=True, errors='replace', timeout=120,
                              env={**os.environ, 'QT_QPA_PLATFORM': 'offscreen'})
    except subprocess.TimeoutExpired:
        return lens_id, {'tags': [], 'complete': False}
    return lens_id, tags_from_report(done.stdout + done.stderr, done.returncode)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--picture', default=str(ROOT / 'runtime/references-3d/53298900875/before.png'))
    parser.add_argument('--jobs', type=int, default=4)
    parser.add_argument('lenses', nargs='*')
    args = parser.parse_args()
    catalog = json.loads((CATALOG / 'catalog.json').read_text())
    wanted = [(i, a) for i, a in lens_assets(catalog) if (not args.lenses or i in args.lenses) and (CATALOG / 'assets' / a).exists()]
    known = json.loads(OUT.read_text()) if OUT.exists() else {}
    with tempfile.TemporaryDirectory() as scratch, ThreadPoolExecutor(max(1, args.jobs)) as pool:
        for lens_id, tags in pool.map(lambda pair: describe(pair[0], pair[1], args.picture, scratch), wanted):
            known[lens_id] = tags
    OUT.write_text(json.dumps(known, indent=1, sort_keys=True) + '\n')
    complete = sum(1 for value in known.values() if value['complete'])
    print(f'{len(wanted)} described; {complete} of {len(known)} complete; written to {OUT}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
