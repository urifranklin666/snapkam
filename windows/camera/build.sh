#!/usr/bin/env bash
# Builds the SnapKam DirectShow camera and its test for one architecture:
#   windows/camera/build.sh x64|x86 OUTDIR
# gives OUTDIR/snapkam-camera64.dll and camera-test64.exe (or ...32).
#
# Uses MinGW-w64: the cross compilers on Linux, or the environment's own g++
# inside MSYS2 (UCRT64 for x64, MINGW32 for x86). CXX overrides the choice.
set -euo pipefail
arch=${1:?x64 or x86}
out=${2:?output directory}
here=$(cd "$(dirname "$0")" && pwd)
case $arch in
    x64) cross=x86_64-w64-mingw32 bits=64 ;;
    x86) cross=i686-w64-mingw32 bits=32 ;;
    *) echo "Unknown architecture: $arch (x64 or x86)" >&2; exit 2 ;;
esac
if [[ -n ${CXX:-} ]]; then
    cxx=$CXX
elif command -v "$cross-g++-posix" >/dev/null; then
    cxx=$cross-g++-posix
elif command -v "$cross-g++" >/dev/null; then
    cxx=$cross-g++
else
    cxx=g++
fi
mkdir -p "$out"
out=$(cd "$out" && pwd)
src=$out/softcam
[[ -f $src/src/softcamcore/DShowSoftcam.cpp ]] || "$here/fetch-softcam.sh" "$src"

# softcam's sources include <Schedule.h>, which is schedule.h on disk: fine on
# Windows, not on Linux.
shim=$out/shim
mkdir -p "$shim"
ln -sf "$src/src/baseclasses/schedule.h" "$shim/Schedule.h"

objects=$out/obj-$arch
mkdir -p "$objects"
# softcam's headers come in as system headers, so that SnapKam's own files can
# build with warnings on without drowning in theirs.
flags=(-std=c++17 -O2 -DUNICODE -D_UNICODE -DNDEBUG -include "$here/mingw_compat.h"
       -I"$here" -isystem "$shim" -isystem "$src/src" -isystem "$src/src/baseclasses")
built=()
compile() { # source, extra flags...
    local source=$1 object
    shift
    object=$objects/$(basename "${source%.cpp}").o
    "$cxx" "${flags[@]}" "$@" -c "$source" -o "$object"
    built+=("$object")
}
for name in amfilter combase dllentry dllsetup mtype source wxdebug wxlist wxutil; do
    compile "$src/src/baseclasses/$name.cpp" -w
done
for name in DShowSoftcam FrameBuffer Misc SenderAPI Watchdog; do
    compile "$src/src/softcamcore/$name.cpp" -w
done
for name in snapkam_camera placeholder; do
    compile "$here/$name.cpp" -Wall -Wextra -Werror
done

libraries=(-s -static -static-libgcc -static-libstdc++ -lstrmiids -lole32 -loleaut32 -luuid -lwinmm -luser32 -lgdi32 -ladvapi32)
# The .def file names the COM entry points plainly; on x86 they are __stdcall.
fixup=()
[[ $arch == x86 ]] && fixup=(-Wl,--enable-stdcall-fixup)
"$cxx" -shared -o "$out/snapkam-camera$bits.dll" "${built[@]}" "$here/snapkam_camera.def" "${fixup[@]}" "${libraries[@]}"
"$cxx" -std=c++17 -O2 -Wall -Wextra -Werror "$here/camera_test.cpp" -o "$out/camera-test$bits.exe" "${libraries[@]}"
echo "Built $out/snapkam-camera$bits.dll and $out/camera-test$bits.exe"
