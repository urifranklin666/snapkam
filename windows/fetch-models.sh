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
fetch face-landmarks/face_detection_full_range.tflite 3698b18f063835bc609069ef052228fbe86d9c9a6dc8dcb7c7c2d69aed2b181b \
    https://storage.googleapis.com/mediapipe-assets/face_detection_full_range.tflite
fetch hair-mask/selfie_multiclass_256x256.tflite c6748b1253a99067ef71f7e26ca71096cd449baefa8f101900ea23016507e0e0 \
    https://storage.googleapis.com/mediapipe-models/image_segmenter/selfie_multiclass_256x256/float32/latest/selfie_multiclass_256x256.tflite
fetch segmentation/selfie-landscape.onnx 7a0adcfdb1715d3b0ff0f61486d8a181c33f4a208343a5abfccbc6540e872d24 \
    https://huggingface.co/onnx-community/mediapipe_selfie_segmentation_landscape/resolve/main/onnx/model.onnx
echo "Models are in $runtime"
