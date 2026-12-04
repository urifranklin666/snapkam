#!/usr/bin/env python3
"""Face landmark helper: 468 points for an upright crop of a face.

Run tools/setup-face-landmarks once. `snapkam --gpu-engine` then starts
    runtime/face-landmarks/venv/bin/python tools/face_landmarks.py --serve
by itself. The helper keeps the MediaPipe face landmark model loaded and
speaks a fixed-size protocol on stdin and stdout:

- It first writes a line "SIZE POINTS": the side of the square crop it wants
  and the number of points it returns.
- Then, until stdin ends, it reads SIZE*SIZE*3 bytes (RGB, top row first) and
  answers with POINTS*3+1 little-endian 32-bit floats: x, y, z of each point
  in crop pixels, then the probability (0..1) that the crop shows a face.

Finding the face and cutting the crop is the caller's work.

When the face landmarker's two further models are there too (the setup script
fetches them: a 478-point landmark model with irises, and a blendshape model
that reads 52 expression scores from 146 of those points; both Apache-2.0,
published by Google with MediaPipe), the first line is "SIZE POINTS EXTRA MODEL" and
each answer has EXTRA more floats: the 52 scores in the model's order
("_neutral" first), then the ten iris points (478-point numbers 468 to 477) as
x, y in crop pixels. The 468 points are then the 478-point model's first 468
(the same points of the face, in the same order; MODEL is 2) and the first
model is not run: it loses a mouth opened wide, putting the lower lip half way
down the opening and the chin short, where the newer one follows both. With
SNAPCAM_FACE_POINTS=first in the environment the points stay the first
model's and the newer one only reads the expression, for comparing the two.
"""
import argparse
import math
import os
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_MODEL = ROOT / 'runtime/face-landmarks/face_landmark.tflite'
IRIS_MODEL = ROOT / 'runtime/face-landmarks/face_landmarks_detector.tflite'
EXPRESSION_MODEL = ROOT / 'runtime/face-landmarks/face_blendshapes.tflite'
# The 146 of the 478 points the blendshape model reads, in its order (MediaPipe's
# face_blendshapes_graph.cc, kLandmarksSubsetIdxs).
EXPRESSION_POINTS = (
    0, 1, 4, 5, 6, 7, 8, 10, 13, 14, 17, 21, 33, 37, 39, 40, 46, 52, 53, 54, 55, 58, 61, 63, 65, 66, 67, 70, 78, 80,
    81, 82, 84, 87, 88, 91, 93, 95, 103, 105, 107, 109, 127, 132, 133, 136, 144, 145, 146, 148, 149, 150, 152, 153,
    154, 155, 157, 158, 159, 160, 161, 162, 163, 168, 172, 173, 176, 178, 181, 185, 191, 195, 197, 234, 246, 249, 251,
    263, 267, 269, 270, 276, 282, 283, 284, 285, 288, 291, 293, 295, 296, 297, 300, 308, 310, 311, 312, 314, 317, 318,
    321, 323, 324, 332, 334, 336, 338, 356, 361, 362, 365, 373, 374, 375, 377, 378, 379, 380, 381, 382, 384, 385, 386,
    387, 388, 389, 390, 397, 398, 400, 402, 405, 409, 415, 454, 466, 468, 469, 470, 471, 472, 473, 474, 475, 476, 477)
EXPRESSION_SCORES = 52
IRIS_POINTS = 10


def read_exact(source, count):
    """Reads `count` bytes, or returns None when the stream ends first."""
    data = bytearray()
    while len(data) < count:
        chunk = source.read(count - len(data))
        if not chunk:
            return None
        data += chunk
    return bytes(data)


def probability(logit):
    """The model reports face presence as a logit."""
    if logit < -60:
        return 0.0
    return 1.0 / (1.0 + math.exp(-logit))


def pack_answer(points, score, count=None):
    """Bytes of one answer: the coordinates of `count` points, the face probability, then any further numbers."""
    split = len(points) if count is None else count * 3
    return struct.pack(f'<{len(points) + 1}f', *points[:split], score, *points[split:])


def serve(infer, size, count, source, sink, extra=0, model=1):
    """Answers crops from `source` on `sink` until `source` ends.

    `infer` maps the RGB bytes of one crop to (coordinates, probability), with
    count*3 coordinates followed by `extra` further numbers. Returns the number
    of crops answered.
    """
    # A fourth number says whose points these are when they are not the first model's.
    announced = f'{size} {count} {extra} {model}' if model != 1 else f'{size} {count} {extra}' if extra else f'{size} {count}'
    sink.write(f'{announced}\n'.encode())
    sink.flush()
    answered = 0
    while True:
        crop = read_exact(source, size * size * 3)
        if crop is None:
            return answered
        points, score = infer(crop)
        if len(points) != count * 3 + extra:
            raise ValueError('The model returned another number of points than announced')
        sink.write(pack_answer(points, score, count))
        sink.flush()
        answered += 1


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--serve', action='store_true', required=True, help='Answer crops on stdin with points on stdout')
    parser.add_argument('--model', type=Path, default=DEFAULT_MODEL)
    parser.add_argument('--plain', action='store_true', help='Points only, even when the expression models are there')
    args = parser.parse_args()
    try:
        import numpy
        from ai_edge_litert.interpreter import Interpreter
    except ImportError:
        sys.exit('The LiteRT runtime is missing. Run tools/setup-face-landmarks.')
    if not args.model.is_file():
        sys.exit(f'Model not found: {args.model}. Run tools/setup-face-landmarks.')
    # The newer pair of models, when they are there, does everything: points, expression, irises.
    if (not args.plain and args.model == DEFAULT_MODEL and os.environ.get('SNAPCAM_FACE_POINTS') != 'first'
            and IRIS_MODEL.is_file() and EXPRESSION_MODEL.is_file()):
        iris = Interpreter(model_path=str(IRIS_MODEL), num_threads=1)
        iris.allocate_tensors()
        iris_input = iris.get_input_details()[0]
        details = iris.get_output_details()
        iris_points = [d['index'] for d in details if int(d['shape'][-1]) == 478 * 3]
        # Two outputs hold one number: the face flag has four dimensions, the other is a tongue score.
        iris_flag = [d['index'] for d in details if int(d['shape'][-1]) == 1 and len(d['shape']) == 4]
        blend = Interpreter(model_path=str(EXPRESSION_MODEL), num_threads=1)
        blend.allocate_tensors()
        blend_input = blend.get_input_details()[0]
        blend_output = blend.get_output_details()[0]
        side = int(iris_input['shape'][1])
        if (len(iris_points) == 1 and len(iris_flag) == 1 and list(blend_input['shape']) == [1, len(EXPRESSION_POINTS), 2]
                and int(blend_output['shape'][-1]) == EXPRESSION_SCORES):
            chosen = numpy.array(EXPRESSION_POINTS)

            def infer_all(crop):
                pixels = numpy.frombuffer(crop, numpy.uint8).reshape(1, side, side, 3).astype(numpy.float32) / 255.0
                iris.set_tensor(iris_input['index'], pixels)
                iris.invoke()
                found = iris.get_tensor(iris_points[0]).reshape(478, 3)
                blend.set_tensor(blend_input['index'], found[chosen, :2][None].astype(numpy.float32))
                blend.invoke()
                scores = blend.get_tensor(blend_output['index']).reshape(-1)
                numbers = found[:468].reshape(-1).tolist() + scores.tolist() + found[468:478, :2].reshape(-1).tolist()
                return numbers, probability(float(iris.get_tensor(iris_flag[0]).reshape(-1)[0]))

            try:
                serve(infer_all, side, 468, sys.stdin.buffer, sys.stdout.buffer, EXPRESSION_SCORES + IRIS_POINTS * 2, model=2)
            except BrokenPipeError:
                pass
            return 0
    # One thread: the model is small, and the cores are wanted elsewhere.
    interpreter = Interpreter(model_path=str(args.model), num_threads=1)
    interpreter.allocate_tensors()
    model_input = interpreter.get_input_details()[0]
    shape = [int(value) for value in model_input['shape']]
    outputs = {int(detail['shape'][-1]): detail['index'] for detail in interpreter.get_output_details()}
    points_size = max(outputs)
    if len(shape) != 4 or shape[1] != shape[2] or shape[3] != 3 or 1 not in outputs or points_size % 3:
        sys.exit('Expected a model with one square RGB input, a point output and a face flag.')
    size = shape[1]

    # The expression reader: the 478-point model on the same crop, enlarged to its size, then the
    # blendshape model on 146 of its points. Its scores do not depend on the crop's scale.
    reader = None
    if not args.plain and IRIS_MODEL.is_file() and EXPRESSION_MODEL.is_file():
        iris = Interpreter(model_path=str(IRIS_MODEL), num_threads=1)
        iris.allocate_tensors()
        iris_input = iris.get_input_details()[0]
        iris_points = [d['index'] for d in iris.get_output_details() if int(d['shape'][-1]) == 478 * 3]
        blend = Interpreter(model_path=str(EXPRESSION_MODEL), num_threads=1)
        blend.allocate_tensors()
        blend_input = blend.get_input_details()[0]
        blend_output = blend.get_output_details()[0]
        side = int(iris_input['shape'][1])
        if (len(iris_points) == 1 and list(blend_input['shape']) == [1, len(EXPRESSION_POINTS), 2]
                and int(blend_output['shape'][-1]) == EXPRESSION_SCORES):
            # Where each pixel of the larger picture falls in the crop, for enlarging it (bilinear).
            at = numpy.clip((numpy.arange(side) + 0.5) * size / side - 0.5, 0, size - 1)
            low = numpy.floor(at).astype(int)
            high = numpy.minimum(low + 1, size - 1)
            part = (at - low).astype(numpy.float32)
            chosen = numpy.array(EXPRESSION_POINTS)

            def reader(pixels):
                rows = pixels[low] * (1 - part)[:, None, None] + pixels[high] * part[:, None, None]
                larger = rows[:, low] * (1 - part)[None, :, None] + rows[:, high] * part[None, :, None]
                iris.set_tensor(iris_input['index'], larger[None].astype(numpy.float32))
                iris.invoke()
                found = iris.get_tensor(iris_points[0]).reshape(478, 3)[:, :2]
                blend.set_tensor(blend_input['index'], found[chosen][None].astype(numpy.float32))
                blend.invoke()
                scores = blend.get_tensor(blend_output['index']).reshape(-1)
                return scores.tolist() + (found[468:478] * (size / side)).reshape(-1).tolist()
    extra = EXPRESSION_SCORES + IRIS_POINTS * 2 if reader else 0

    def infer(crop):
        pixels = numpy.frombuffer(crop, numpy.uint8).reshape(1, size, size, 3).astype(numpy.float32) / 255.0
        interpreter.set_tensor(model_input['index'], pixels)
        interpreter.invoke()
        points = interpreter.get_tensor(outputs[points_size]).reshape(-1).tolist()
        if reader:
            points += reader(pixels[0])
        return points, probability(float(interpreter.get_tensor(outputs[1]).reshape(-1)[0]))

    try:
        serve(infer, size, points_size // 3, sys.stdin.buffer, sys.stdout.buffer, extra)
    except BrokenPipeError:
        pass
    return 0


if __name__ == '__main__':
    sys.exit(main())
