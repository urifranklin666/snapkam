#!/usr/bin/env bash
# Builds SnapKam for Windows and makes SnapKam-Setup.exe.
#
#   windows/build-msys2.sh [--stage-only]
#
# Runs in an MSYS2 UCRT64 shell on Windows, as .github/workflows/windows.yml
# does; windows/README.md lists the MSYS2 packages it needs. It leaves:
#   dist/SnapKam/           the program and everything it needs, as installed
#   build/windows/tests/    the Windows checks (CI runs them)
#   dist/SnapKam-Setup.exe  the installer (not with --stage-only)
# SNAPKAM_VERSION sets the version the installer shows (default 0.1.0).
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
stage_only=false
[[ ${1:-} == --stage-only ]] && stage_only=true
if [[ ${MSYSTEM:-} != UCRT64 ]]; then
    echo "Run this in an MSYS2 UCRT64 shell." >&2
    exit 1
fi
version=${SNAPKAM_VERSION:-0.1.0}
build=$root/build/windows
dist=$root/dist/SnapKam
rm -rf -- "$dist" "$build/tests"
mkdir -p "$build/app" "$build/tests" "$dist"

# MSYS2 may name Qt 6's tools with or without a suffix: find them.
qmake=
for candidate in qmake6 qmake-qt6 qmake; do
    if command -v "$candidate" >/dev/null && [[ $("$candidate" -query QT_VERSION 2>/dev/null) == 6.* ]]; then
        qmake=$(command -v "$candidate")
        break
    fi
done
[[ -n $qmake ]] || { echo "Qt 6's qmake was not found." >&2; exit 1; }
qt_dir() { cygpath -u "$("$qmake" -query "$1")"; }
windeployqt=
for candidate in "$(command -v windeployqt6 || true)" "$(command -v windeployqt-qt6 || true)" \
                 "$(qt_dir QT_INSTALL_BINS)/windeployqt.exe" "$(qt_dir QT_INSTALL_LIBEXECS)/windeployqt.exe"; do
    if [[ -n $candidate && -x $candidate ]]; then
        windeployqt=$candidate
        break
    fi
done
[[ -n $windeployqt ]] || { echo "Qt 6's windeployqt was not found." >&2; exit 1; }
echo "Qt $("$qmake" -query QT_VERSION): $qmake, $windeployqt"

echo "== The program"
make_tool=$(command -v mingw32-make || command -v make)
(cd "$build/app" && "$qmake" "$root/native/snapkam.pro" CONFIG+=release CONFIG-=debug_and_release && "$make_tool" -j"$(nproc)")
exe=$build/app/snapkam.exe
[[ -f $exe ]] || exe=$build/app/release/snapkam.exe

echo "== The camera, 64-bit for 64-bit apps and 32-bit for 32-bit ones"
windows/camera/build.sh x64 "$build/camera"
PATH="/mingw32/bin:$PATH" CXX=/mingw32/bin/g++ windows/camera/build.sh x86 "$build/camera"

echo "== Windows checks"
headers=$(qt_dir QT_INSTALL_HEADERS)
qt=(-I"$headers" -I"$headers/QtCore" -I"$headers/QtGui" -L"$(qt_dir QT_INSTALL_LIBS)")
check_flags=(-std=c++17 -O1 -Wall -Wextra -D_USE_MATH_DEFINES -Inative/src "${qt[@]}")
g++ "${check_flags[@]}" native/tests/pipehelper_test.cpp native/src/pipehelper.cpp -lQt6Core -o "$build/tests/pipehelper-test.exe"
g++ "${check_flags[@]}" native/tests/platformpaths_test.cpp native/src/platformpaths.cpp -lQt6Core -o "$build/tests/platformpaths-test.exe"
g++ "${check_flags[@]}" native/tests/resourcefetch_test.cpp native/src/resourcefetch.cpp -lQt6Core -o "$build/tests/resourcefetch-test.exe"
g++ "${check_flags[@]}" native/tests/densefacemesh_test.cpp -lQt6Gui -lQt6Core -o "$build/tests/densefacemesh-test.exe"
g++ "${check_flags[@]}" native/tests/windowscamera_test.cpp native/src/windowscamera.cpp -lQt6Gui -lQt6Core -ladvapi32 \
    -o "$build/tests/windowscamera-test.exe"
cp "$build/camera/camera-test64.exe" "$build/camera/camera-test32.exe" "$build/camera/snapkam-camera64.dll" \
   "$build/camera/snapkam-camera32.dll" "$build/tests/"

echo "== Staging dist/SnapKam"
cp "$exe" "$dist/snapkam.exe"
"$windeployqt" --release --qmldir "$root/native/src" --no-translations --no-opengl-sw --compiler-runtime "$dist/snapkam.exe"
# MSYS2's Qt looks for its QML modules and plugins under share/qt6 beside the
# program; windeployqt puts them in qml/ and in folders beside it. qt.conf
# tells Qt where they are.
printf '[Paths]\nPrefix = .\nPlugins = .\nQmlImports = qml\nQml2Imports = qml\n' > "$dist/qt.conf"
cp "$build/camera/snapkam-camera64.dll" "$build/camera/snapkam-camera32.dll" "$dist/"
cp "$(command -v innoextract)" "$dist/innoextract.exe"

# Every DLL the program, its plugins and innoextract need from MSYS2, which
# windeployqt leaves out (ANGLE, libarchive, dlib, FFmpeg and their own).
copy_dependencies() {
    local file dll
    for file in "$@"; do
        ntldd -R "$file" 2>/dev/null | tr '\\' '/' | awk '{print $3}' | grep -i '/ucrt64/bin/' || true
    done | sort -u | while read -r dll; do
        dll=$(cygpath -u "$dll")
        [[ -f $dist/$(basename "$dll") ]] || cp "$dll" "$dist/"
    done
}
mapfile -t binaries < <(find "$dist" \( -name '*.exe' -o -name '*.dll' \) ! -name 'snapkam-camera32.dll')
copy_dependencies "${binaries[@]}"
# The tests run against the same DLLs.
mapfile -t tests < <(find "$build/tests" -name '*-test.exe' ! -name 'camera-test*')
for test in "${tests[@]}"; do
    ntldd -R "$test" 2>/dev/null | tr '\\' '/' | awk '{print $3}' | grep -i '/ucrt64/bin/' | while read -r dll; do
        dll=$(cygpath -u "$dll")
        [[ -f $build/tests/$(basename "$dll") ]] || cp "$dll" "$build/tests/"
    done || true
done

mkdir -p "$dist/tools"
cp tools/*.py "$dist/tools/"
# The engine's own resources (native/bin/make-own-bundle): the shaders, the
# Candide model, the face mesh and our own tracking files. Without them an
# installed app has no resources of its own to draw a Lens with.
if [ ! -d "$root/runtime/own-bundle/CoreResources.bundle" ]; then
    echo "No own resources at runtime/own-bundle; run native/bin/make-own-bundle first." >&2
    exit 1
fi
mkdir -p "$dist/runtime"
cp -r "$root/runtime/own-bundle" "$dist/runtime/"
windows/fetch-models.sh "$dist/runtime"
windows/fetch-python.sh "$dist/python"
cp LICENSE "$dist/LICENSE.txt"
cp windows/THIRD-PARTY.txt "$dist/THIRD-PARTY.txt"
echo "Staged $(du -sh "$dist" | cut -f1) in $dist"

$stage_only && exit 0
echo "== The installer"
makensis -V2 -DVERSION="$version" -DDIST="$(cygpath -w "$dist")" \
    -DOUTFILE="$(cygpath -w "$root/dist/SnapKam-Setup.exe")" windows/installer/snapkam.nsi
echo "Built $root/dist/SnapKam-Setup.exe"
