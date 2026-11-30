#!/usr/bin/env python3
"""Make a preview picture for every Lens in the local catalog.

Each Lens is drawn once by the native GPU engine on a sample portrait and the
middle of the frame is saved as a small JPEG in runtime/lens-thumbnails
(ignored, local), named by Lens ID. The native app's Lens browser shows them.
Lenses that already have one are skipped; --force redraws.

    python3 tools/lens_thumbnails.py [--picture FACE.png] [--force] [LENS_ID ...]
"""
import argparse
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
OUT = RUNTIME / 'lens-thumbnails'
NATIVE = Path(os.environ.get('SNAPKAM_BIN') or ROOT / 'native/build/snapkam')
FACE_MODEL = Path(os.environ.get('SNAPKAM_FACE_MODEL') or ROOT / 'native/build/face-deps/share/shape_predictor_68_face_landmarks.dat')
CORE_RESOURCES = Path(os.environ.get('SNAPKAM_CORE_RESOURCES') or ROOT / 'Snap Camera/CoreResources.bundle')


def crop_filter(width, height, size):
    """ffmpeg filter that keeps the middle square of a frame and scales it to `size`."""
    if width <= 0 or height <= 0 or size <= 0:
        raise ValueError('Sizes must be positive')
    side = min(width, height)
    return f'crop={side}:{side}:{(width - side) // 2}:{(height - side) // 2},scale={size}:{size}:flags=lanczos'


def lens_assets(catalog):
    """(Lens ID, asset file name) for every catalog Lens that has an unlock record with an asset."""
    result = []
    for lens in catalog.get('lenses', []):
        lens_id = str(lens.get('unlockable_id', ''))
        asset = catalog.get('unlocks', {}).get(lens_id, {}).get('asset')
        if lens_id and asset:
            result.append((lens_id, asset))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('lenses', nargs='*', help='Lens IDs (default: all)')
    parser.add_argument('--picture', type=Path, default=ROOT / 'runtime/references/camera.png')
    parser.add_argument('--size', type=int, default=256)
    parser.add_argument('--force', action='store_true')
    args = parser.parse_args()
    if not NATIVE.is_file() or not args.picture.is_file():
        sys.exit('Need a built native/build/snapkam and a portrait picture (see --picture).')
    wanted = set(args.lenses)
    OUT.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, QT_QPA_PLATFORM='offscreen')
    made = failed = skipped = 0
    with tempfile.TemporaryDirectory() as directory:
        for lens_id, asset in lens_assets(json.loads((CATALOG / 'catalog.json').read_text())):
            target = OUT / f'{lens_id}.jpg'
            if (wanted and lens_id not in wanted) or (target.is_file() and not args.force):
                skipped += 1
                continue
            frame = Path(directory) / f'{lens_id}.png'
            # Twelve frames, so effects that build up over frames (glows, trails) show.
            command = [str(NATIVE), '--gpu-post-effects', '--run-scripts', '--frames', '12', '--render-frame', str(args.picture),
                       '--save-frame', str(frame), '--lens-archive', str(CATALOG / 'assets' / asset), '--core-resources',
                       str(CORE_RESOURCES)]
            if FACE_MODEL.is_file():
                command += ['--face-model', str(FACE_MODEL)]
            try:
                subprocess.run(command, capture_output=True, env=env, timeout=120)
                size = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries', 'stream=width,height',
                                       '-of', 'csv=p=0', str(frame)], capture_output=True, text=True, check=True).stdout.strip().split(',')
                subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', '-i', str(frame), '-vf',
                                crop_filter(int(size[0]), int(size[1]), args.size), '-q:v', '4', str(target)], check=True)
                made += 1
            except (OSError, ValueError, subprocess.SubprocessError):
                failed += 1
    print(f'{made} made, {skipped} skipped, {failed} failed; pictures are in {OUT}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
