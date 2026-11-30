#!/usr/bin/env bash
# Fetches softcam (MIT licence, https://github.com/tshino/softcam) at the
# commit SnapKam was checked against and applies SnapKam's patch to it.
#   windows/camera/fetch-softcam.sh DESTINATION
set -euo pipefail
dest=${1:?destination directory}
here=$(cd "$(dirname "$0")" && pwd)
commit=fa38d892bd931b761588f9b7641ba49f006953f0
rm -rf -- "$dest"
git clone --quiet "${SOFTCAM_REPOSITORY:-https://github.com/tshino/softcam.git}" "$dest"
git -C "$dest" -c advice.detachedHead=false checkout --quiet "$commit"
test "$(git -C "$dest" rev-parse HEAD)" = "$commit"
git -C "$dest" apply --whitespace=nowarn "$here/softcam.patch"
