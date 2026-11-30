#!/usr/bin/env bash
# Puts a private Python for SnapKam's helpers into DEST: the Python Software
# Foundation's own Windows build (the NuGet package "python"), with the
# helpers' libraries (windows/python-requirements.txt) installed for Windows.
#
#   windows/fetch-python.sh DEST
#
# Runs on Linux or in MSYS2. Needs curl, sha256sum, and a python3 with pip,
# which only downloads the Windows wheels: nothing runs from them here.
set -euo pipefail
dest=${1:?destination directory}
here=$(cd "$(dirname "$0")" && pwd)
version=3.12.10
sum=0eb85c2dfccccf1b17352de4c397f69194035b7d37149eacc16f1147d93de3b8
cache=${SNAPKAM_DOWNLOADS:-$here/../build/downloads}
mkdir -p "$cache"
package=$cache/python.$version.nupkg
if [[ ! -f $package ]] || ! echo "$sum  $package" | sha256sum --check --status; then
    curl --fail --location --retry 2 -o "$package.part" "https://api.nuget.org/v3-flatcontainer/python/$version/python.$version.nupkg"
    echo "$sum  $package.part" | sha256sum --check --status || { rm -f -- "$package.part"; echo "Checksum mismatch: python.$version.nupkg" >&2; exit 1; }
    mv -- "$package.part" "$package"
fi

rm -rf -- "$dest"
mkdir -p "$dest"
# The package's tools/ folder is the Python installation.
python3 -I - "$package" "$dest" <<'PY'
import pathlib
import sys
import urllib.parse
import zipfile

package, dest = sys.argv[1], pathlib.Path(sys.argv[2])
with zipfile.ZipFile(package) as archive:
    for info in archive.infolist():
        name = urllib.parse.unquote(info.filename)
        if not name.startswith('tools/') or name.endswith('/'):
            continue
        relative = pathlib.PurePosixPath(name).relative_to('tools')
        if '..' in relative.parts:
            sys.exit(f'Unsafe path in the package: {name}')
        target = dest.joinpath(*relative.parts)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(archive.read(info))
PY

# Parts of the standard library no helper uses.
for part in Lib/test Lib/idlelib Lib/tkinter Lib/turtledemo Lib/ensurepip Lib/venv tcl; do
    rm -rf -- "${dest:?}/$part"
done
rm -f -- "$dest"/DLLs/_tkinter.pyd "$dest"/DLLs/tcl*.dll "$dest"/DLLs/tk*.dll

python3 -m pip install --quiet --disable-pip-version-check --no-compile --target "$dest/Lib/site-packages" \
    --platform win_amd64 --python-version 3.12 --implementation cp --abi cp312 --only-binary=:all: \
    -r "$here/python-requirements.txt"
# Nothing installs or compiles anything with it later.
rm -rf -- "${dest:?}/include" "$dest/libs" "$dest"/Lib/site-packages/pip "$dest"/Lib/site-packages/pip-*.dist-info \
    "$dest/Lib/site-packages/bin"
echo "Python $version for SnapKam's helpers is in $dest"
