#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
installer=${1:-Snap_Camera_1.21.0.exe}
for command in python3 innoextract wine x86_64-w64-mingw32-g++ ffmpeg git; do
    command -v "$command" >/dev/null || { echo "Missing prerequisite: $command" >&2; exit 1; }
done
python3 - "$installer" <<'PY'
import hashlib,sys
from pathlib import Path
p=Path(sys.argv[1])
if hashlib.md5(p.read_bytes()).hexdigest() != 'ec0816368314db8a35ddf06784ffadfe':
    sys.exit('Unsupported installer: expected original Snap Camera 1.21.0')
PY
mkdir -p runtime evidence
if [[ -f 'runtime/app/Snap Camera Linux.exe' ]]; then
    echo 'Already prepared. Run ./snapcam; rebuild only with the client stopped.'
    exit 0
fi
if [[ ! -d upstream/.git ]]; then
    git clone https://github.com/jaku/SnapCameraPreservation.git upstream
    git -C upstream checkout 758aabc3d5b9c5817bdf2e162b6089ed3506b877
fi
innoextract -d runtime "$installer" > evidence/extraction.log
./bridge/build.sh > evidence/build.log 2>&1
python3 tools/patch.py 'runtime/app/Snap Camera.exe' 'upstream/Snap Camera.bps' 'runtime/app/Snap Camera Linux.exe' > evidence/patch-final.json
export WINEPREFIX="$PWD/runtime/prefix"
WINEDEBUG=-all wineboot -u > evidence/wineboot.log 2>&1
mkdir -p "$WINEPREFIX/drive_c/windows/Fonts"
python3 - <<'PY'
from pathlib import Path
import shutil,os
fonts=Path(os.environ['WINEPREFIX'])/'drive_c/windows/Fonts'
for root in [Path('/usr/share/fonts/liberation'), Path('/usr/share/fonts/TTF')]:
    if root.exists():
        for font in root.glob('*.ttf'):
            shutil.copy2(font,fonts/font.name)
p=Path('/usr/share/fonts/noto/NotoSans-Regular.ttf')
if p.exists():shutil.copy2(p,fonts/p.name)
if not list(fonts.glob('*.ttf')):
    raise SystemExit('Install Liberation or DejaVu TrueType fonts, then copy them into runtime/prefix/drive_c/windows/Fonts')
PY
printf '%s\n' 'Ready: ./snapcam --test-pattern (requires a dedicated loopback output; see docs/development.md)'
