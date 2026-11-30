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
"""
import argparse
import math
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_MODEL = ROOT / 'runtime/face-landmarks/face_landmark.tflite'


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


def pack_answer(points, score):
    """Bytes of one answer: the point coordinates, then the face probability."""
    return struct.pack(f'<{len(points) + 1}f', *points, score)


def serve(infer, size, count, source, sink):
    """Answers crops from `source` on `sink` until `source` ends.

    `infer` maps the RGB bytes of one crop to (coordinates, probability), with
    count*3 coordinates. Returns the number of crops answered.
    """
    sink.write(f'{size} {count}\n'.encode())
    sink.flush()
    answered = 0
    while True:
        crop = read_exact(source, size * size * 3)
        if crop is None:
            return answered
        points, score = infer(crop)
        if len(points) != count * 3:
            raise ValueError('The model returned another number of points than announced')
        sink.write(pack_answer(points, score))
        sink.flush()
        answered += 1


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--serve', action='store_true', required=True, help='Answer crops on stdin with points on stdout')
    parser.add_argument('--model', type=Path, default=DEFAULT_MODEL)
    args = parser.parse_args()
    try:
        import numpy
        from ai_edge_litert.interpreter import Interpreter
    except ImportError:
        sys.exit('The LiteRT runtime is missing. Run tools/setup-face-landmarks.')
    if not args.model.is_file():
        sys.exit(f'Model not found: {args.model}. Run tools/setup-face-landmarks.')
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

    def infer(crop):
        pixels = numpy.frombuffer(crop, numpy.uint8).reshape(1, size, size, 3).astype(numpy.float32) / 255.0
        interpreter.set_tensor(model_input['index'], pixels)
        interpreter.invoke()
        points = interpreter.get_tensor(outputs[points_size]).reshape(-1)
        return points.tolist(), probability(float(interpreter.get_tensor(outputs[1]).reshape(-1)[0]))

    try:
        serve(infer, size, points_size // 3, sys.stdin.buffer, sys.stdout.buffer)
    except BrokenPipeError:
        pass
    return 0


if __name__ == '__main__':
    sys.exit(main())
