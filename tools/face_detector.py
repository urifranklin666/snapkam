#!/usr/bin/env python3
"""Face detector helper: where the faces are in a picture.

Run tools/setup-face-landmarks once. `snapkam --gpu-engine` then starts
    runtime/face-landmarks/venv/bin/python tools/face_detector.py --serve
by itself. The helper keeps the MediaPipe full-range face detector loaded. It
finds small, dim and turned faces, which starts tools/face_landmarks.py off.

- It first writes a line "SIZE FACES": the side of the square picture it
  wants and how many faces an answer holds.
- Then, until stdin ends, it reads SIZE*SIZE*3 bytes (RGB, top row first; a
  wider picture is scaled to fit and centered, the rest black) and answers
  with FACES*9 little-endian 32-bit floats, per face: box center x, y, box
  width, height, the right eye's x, y, the left eye's x, y (all in picture
  pixels; right and left are the person's own) and the probability. Best
  first; unused places hold zeros.
"""
import argparse
import math
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_MODEL = ROOT / 'runtime/face-landmarks/face_detection_full_range.tflite'
FACES = 4
FIELDS = 9


def read_exact(source, count):
    """Reads `count` bytes, or returns None when the stream ends first."""
    data = bytearray()
    while len(data) < count:
        chunk = source.read(count - len(data))
        if not chunk:
            return None
        data += chunk
    return bytes(data)


def grid_anchors(grid):
    """Anchor centers of a grid x grid layer with one anchor per cell, as fractions of the picture."""
    return [((x + 0.5) / grid, (y + 0.5) / grid) for y in range(grid) for x in range(grid)]


def decode(regressors, logits, anchors, size, threshold=0.5):
    """Faces above `threshold` as (cx, cy, w, h, rex, rey, lex, ley, probability), in pixels.

    `regressors` holds 16 values per anchor: box center offset, box size, then
    six keypoints (right eye, left eye, ...), all in pixels relative to the
    anchor's center. `logits` holds one value per anchor.
    """
    floor = math.log(threshold / (1 - threshold))
    faces = []
    for index, logit in enumerate(logits):
        if logit < floor:
            continue
        ax, ay = anchors[index][0] * size, anchors[index][1] * size
        r = regressors[index * 16:index * 16 + 8]
        faces.append((r[0] + ax, r[1] + ay, r[2], r[3], r[4] + ax, r[5] + ay, r[6] + ax, r[7] + ay,
                      1.0 / (1.0 + math.exp(-min(logit, 60.0)))))
    return faces


def overlap(a, b):
    """Intersection over union of two faces' boxes."""
    left, right = max(a[0] - a[2] / 2, b[0] - b[2] / 2), min(a[0] + a[2] / 2, b[0] + b[2] / 2)
    top, bottom = max(a[1] - a[3] / 2, b[1] - b[3] / 2), min(a[1] + a[3] / 2, b[1] + b[3] / 2)
    shared = max(0.0, right - left) * max(0.0, bottom - top)
    total = a[2] * a[3] + b[2] * b[3] - shared
    return shared / total if total > 0 else 0.0


def strongest(faces, limit=FACES, max_overlap=0.3):
    """The most probable faces, dropping any that overlaps a more probable one."""
    kept = []
    for face in sorted(faces, key=lambda face: -face[8]):
        if all(overlap(face, other) <= max_overlap for other in kept):
            kept.append(face)
            if len(kept) == limit:
                break
    return kept


def pack_answer(faces):
    values = [value for face in faces[:FACES] for value in face]
    values += [0.0] * (FACES * FIELDS - len(values))
    return struct.pack(f'<{FACES * FIELDS}f', *values)


def serve(detect, size, source, sink):
    """Answers pictures from `source` on `sink` until `source` ends. Returns the number answered."""
    sink.write(f'{size} {FACES}\n'.encode())
    sink.flush()
    answered = 0
    while True:
        picture = read_exact(source, size * size * 3)
        if picture is None:
            return answered
        sink.write(pack_answer(detect(picture)))
        sink.flush()
        answered += 1


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--serve', action='store_true', required=True, help='Answer pictures on stdin with faces on stdout')
    parser.add_argument('--model', type=Path, default=DEFAULT_MODEL)
    args = parser.parse_args()
    try:
        import numpy
        from ai_edge_litert.interpreter import Interpreter
    except ImportError:
        sys.exit('The LiteRT runtime is missing. Run tools/setup-face-landmarks.')
    if not args.model.is_file():
        sys.exit(f'Model not found: {args.model}. Run tools/setup-face-landmarks.')
    interpreter = Interpreter(model_path=str(args.model), num_threads=1)
    interpreter.allocate_tensors()
    model_input = interpreter.get_input_details()[0]
    shape = [int(value) for value in model_input['shape']]
    outputs = {int(detail['shape'][-1]): detail for detail in interpreter.get_output_details()}
    if len(shape) != 4 or shape[1] != shape[2] or shape[3] != 3 or 16 not in outputs or 1 not in outputs:
        sys.exit('Expected a face detector with one square RGB input, a 16-value box output and a score output.')
    size = shape[1]
    count = int(outputs[1]['shape'][1])
    grid = math.isqrt(count)
    if grid * grid != count:
        sys.exit('Expected the full-range detector, which has one anchor per cell of a square grid.')
    anchors = grid_anchors(grid)

    def detect(picture):
        pixels = numpy.frombuffer(picture, numpy.uint8).reshape(1, size, size, 3).astype(numpy.float32) / 127.5 - 1.0
        interpreter.set_tensor(model_input['index'], pixels)
        interpreter.invoke()
        logits = interpreter.get_tensor(outputs[1]['index']).reshape(-1)
        regressors = interpreter.get_tensor(outputs[16]['index']).reshape(-1)
        # Only the few anchors above the threshold are worth decoding.
        hits = numpy.nonzero(logits > 0)[0].tolist()
        return strongest(decode([value for hit in hits for value in regressors[hit * 16:hit * 16 + 16].tolist()],
                                [float(logits[hit]) for hit in hits], [anchors[hit] for hit in hits], size))

    try:
        serve(detect, size, sys.stdin.buffer, sys.stdout.buffer)
    except BrokenPipeError:
        pass
    return 0


if __name__ == '__main__':
    sys.exit(main())
