#!/usr/bin/env bash
# Compiles SnapKam's native sources for Windows with MinGW-w64, -fsyntax-only,
# against Qt 6's Windows headers, to catch Windows-only compile errors on Linux
# before CI does. Nothing is linked and moc's output is not checked.
#
#   windows/check-syntax.sh [native/src/FILE.cpp ...]
#
# With no files, every source the Windows build compiles is checked. Needs
# x86_64-w64-mingw32-g++, curl, zstd, python3, and the EGL, GLES3, duktape and
# dlib headers of this system (libegl-dev, libgles-dev, duktape-dev,
# libdlib-dev on Ubuntu). Qt, libarchive and zstd come from conda-forge's
# win-64 packages, fetched once into build/windows-syntax and checked.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
cache=${SNAPKAM_SYNTAX_CACHE:-$root/build/windows-syntax}
mkdir -p "$cache/packages" "$cache/headers"

packages=(
    "qt6-main-6.12.1-pl5321hd7eaefa_2.conda 924839a22a3766fe2f82be33675be1bed04a5651fdfef8db34118aed10625900"
    "qt6-multimedia-6.12.1-pl5321h6d1720d_0.conda f1e493467401a2ccc2272da781e23f65680bb16f9738b5c09f8788ea268b382f"
    "libarchive-3.8.11-lgpl_hb42df8c_0.conda bb96ef0d99317345a211028262629316ee02a685bcf224c56bf59d40c1de1314"
    "zstd-1.6.0-h49982e4_0.conda 695ba7625e42c1daf7d8bc1182ffa323c3792c56bda054bf29a2a4536b40b039"
)
win=$cache/win64
if [[ ! -f $win/.ready ]]; then
    rm -rf -- "$win"
    mkdir -p "$win"
    for entry in "${packages[@]}"; do
        read -r name sum <<<"$entry"
        file=$cache/packages/$name
        [[ -f $file ]] || curl --fail --location --retry 2 -o "$file" "https://conda.anaconda.org/conda-forge/win-64/$name"
        echo "$sum  $file" | sha256sum --check --status || { echo "Checksum mismatch: $name" >&2; exit 1; }
        unpacked=$cache/unpacked/${name%.conda}
        rm -rf -- "$unpacked"
        mkdir -p "$unpacked"
        python3 -I -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' "$file" "$unpacked"
        for part in "$unpacked"/pkg-*.tar.zst; do
            zstd -dc "$part" | tar -x -C "$win"
        done
    done
    touch "$win/.ready"
fi

# Platform-neutral headers of this system, copied so that no Linux header can
# reach the Windows compile.
headers=$cache/headers
for dir in EGL GLES2 GLES3 KHR dlib; do
    [[ -d $headers/$dir ]] || cp -r "/usr/include/$dir" "$headers/$dir"
done
for file in duktape.h duk_config.h; do
    [[ -f $headers/$file ]] || cp "/usr/include/$file" "$headers/$file"
done
# moc's output is not checked: an empty main.moc stands in for it.
: > "$headers/main.moc"

qt=$win/Library/include/qt6
# The defines are snapkam.pro's for Windows.
flags=(-std=c++17 -fsyntax-only -Wall -Wextra -DUNICODE -D_UNICODE -D_USE_MATH_DEFINES -DSNAPCAM_DLIB
       -I"$root/native/src" -I"$qt" -I"$win/Library/include")
for module in QtCore QtGui QtQml QtQuick QtQuickControls2 QtMultimedia QtConcurrent QtNetwork; do
    flags+=(-I"$qt/$module")
done
flags+=(-isystem "$headers")

if (($#)); then
    sources=("$@")
else
    # Every source named in snapkam.pro, and the Windows-only ones.
    mapfile -t sources < <(grep -oE 'src/[A-Za-z0-9_]+\.cpp' "$root/native/snapkam.pro" | sort -u | sed 's|^|native/|')
fi
cxx=${CXX:-x86_64-w64-mingw32-g++-posix}
command -v "$cxx" >/dev/null || cxx=x86_64-w64-mingw32-g++
failed=0
for source in "${sources[@]}"; do
    if ! "$cxx" "${flags[@]}" "$root/${source#"$root"/}" 2> "$cache/last.err"; then
        echo "FAILED: $source"
        grep -E 'error' "$cache/last.err" | head -20
        failed=1
    elif grep -q 'warning' "$cache/last.err"; then
        echo "warnings: $source"
        grep -E 'warning' "$cache/last.err" | head -10
    fi
done
((failed)) && exit 1
echo "Windows syntax check passed (${#sources[@]} files)"
