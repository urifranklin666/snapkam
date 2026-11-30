#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p runtime/app
compiler=${CXX:-x86_64-w64-mingw32-g++}
for item in sc screadwrite; do
    destination=sc
    if [[ $item == screadwrite ]]; then destination=SCReadWrite; fi
    "$compiler" -std=c++17 -Wall -Wextra -O2 -shared -static bridge/camera.cpp "bridge/$item.def" \
        -o "runtime/app/$destination.dll" -lmfplat -lmf -lmfreadwrite -lmfuuid -lole32 -lws2_32 -luuid
done
"$compiler" -std=c++17 -Wall -Wextra -O2 -static bridge/output.cpp -o runtime/app/snap-output.exe -lws2_32
