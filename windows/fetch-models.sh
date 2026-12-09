#!/usr/bin/env bash
# Puts the helpers' models into RUNTIME where tools/ looks for them, with the
# checksums tools/setup-face-landmarks, setup-segmentation and setup-hair-mask
# use. All are Apache-2.0: MediaPipe's, as Google publishes them, and its
# selfie segmentation converted to ONNX by onnx-community.
#
#   windows/fetch-models.sh RUNTIME
set -euo pipefail
runtime=${1:?runtime directory}

fetch() { # where under RUNTIME, sha256, url
    local target=$runtime/$1
    if [[ -f $target ]] && echo "$2  $target" | sha256sum --check --status; then
        return
    fi
    mkdir -p "$(dirname "$target")"
    curl --fail --location --retry 2 -o "$target.part" "$3"
    if ! echo "$2  $target.part" | sha256sum --check --status; then
        rm -f -- "$target.part"
        echo "Checksum mismatch: $3" >&2
        exit 1
    fi
    mv -- "$target.part" "$target"
}

fetch face-landmarks/face_landmark.tflite 1055cb9d4a9ca8b8c688902a3a5194311138ba256bcc94e336d8373a5f30c814 \
    https://storage.googleapis.com/mediapipe-assets/face_landmark.tflite
# Body and hand tracking (Apache-2.0, Google's MediaPipe task bundles): the
# helpers' pose landmark model and hand landmark model.
fetch pose-landmarks/pose_landmarker_full.task 5134a3aad27a58b93da0088d431f366da362b44e3ccfbe3462b3827a839011b1 \
    https://storage.googleapis.com/mediapipe-models/pose_landmarker/pose_landmarker_full/float16/1/pose_landmarker_full.task
fetch pose-landmarks/hand_landmarker.task fbc2a30080c3c557093b5ddfc334698132eb341044ccee322ccf8bcf3607cde1 \
    https://storage.googleapis.com/mediapipe-models/hand_landmarker/hand_landmarker/float16/1/hand_landmarker.task
fetch face-landmarks/face_detection_full_range.tflite 3698b18f063835bc609069ef052228fbe86d9c9a6dc8dcb7c7c2d69aed2b181b \
    https://storage.googleapis.com/mediapipe-assets/face_detection_full_range.tflite
# The face landmarker bundle: its 478-point landmark model and its blendshape model, which
# tools/face_landmarks.py uses for the face's points, expression and irises when they are there.
landmarker=$runtime/face-landmarks
if ! { echo "c7d54204ce0448474c7f3fa9af494787c0965cbdd6f20fc72867e43046bd43d5  $landmarker/face_landmarks_detector.tflite" | sha256sum --check --status 2>/dev/null &&
       echo "4f36dded049db18d76048567439b2a7f58f1daabc00d78bfe8f3ad396a2d2082  $landmarker/face_blendshapes.tflite" | sha256sum --check --status 2>/dev/null; }; then
    fetch face-landmarks/face_landmarker.task 64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff \
        https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/face_landmarker.task
    # The bundle is a zip archive; Python is there wherever this runs, unzip not always.
    "$(command -v python3 || command -v python)" - "$landmarker" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1] + '/face_landmarker.task') as bundle:
    for name in ('face_landmarks_detector.tflite', 'face_blendshapes.tflite'):
        bundle.extract(name, sys.argv[1])
PY
    rm -f -- "$landmarker/face_landmarker.task"
    echo "c7d54204ce0448474c7f3fa9af494787c0965cbdd6f20fc72867e43046bd43d5  $landmarker/face_landmarks_detector.tflite" | sha256sum --check --status
    echo "4f36dded049db18d76048567439b2a7f58f1daabc00d78bfe8f3ad396a2d2082  $landmarker/face_blendshapes.tflite" | sha256sum --check --status
fi
fetch hair-mask/selfie_multiclass_256x256.tflite c6748b1253a99067ef71f7e26ca71096cd449baefa8f101900ea23016507e0e0 \
    https://storage.googleapis.com/mediapipe-models/image_segmenter/selfie_multiclass_256x256/float32/latest/selfie_multiclass_256x256.tflite
fetch segmentation/selfie-landscape.onnx 7a0adcfdb1715d3b0ff0f61486d8a181c33f4a208343a5abfccbc6540e872d24 \
    https://huggingface.co/onnx-community/mediapipe_selfie_segmentation_landscape/resolve/main/onnx/model.onnx
echo "Models are in $runtime"
