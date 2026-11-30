#!/usr/bin/env python3
"""Write a hair mask for an image: white where the person's hair is.

Hair Lenses hide the wearer's own hair before the wig goes on. The original
does it with a model of its own; this helper only says where the hair is, and
the engine paints it over (native/src/hairhide.h). Pass the mask to the native
renderer as `--segmentation-mask hair=MASK.png`.

Run tools/setup-hair-mask once, then:
    runtime/face-landmarks/venv/bin/python tools/hair_mask.py INPUT.png MASK.png

The model is MediaPipe's multi-class selfie segmentation (256x256, RGB in
0..1, six classes of which the second is hair). Images are read and written
with ffmpeg.

For a live camera the model stays loaded in one process:
    runtime/face-landmarks/venv/bin/python tools/hair_mask.py --serve
It speaks as tools/segment.py does: first a line "WIDTH HEIGHT", then for
each frame of WIDTH*HEIGHT*3 bytes of RGB, WIDTH*HEIGHT mask bytes.
`snapkam --gpu-engine` starts it this way by itself.
"""
import argparse
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_MODEL = ROOT / 'runtime/hair-mask/selfie_multiclass_256x256.tflite'
HAIR = 1  # of: background, hair, body skin, face skin, clothes, other


def hair_share(scores, hair=HAIR):
    """The share of each point that is hair, 0 to 1, from one row of class scores per point.

    `scores` is a list of rows, each a list of per-class numbers that are either
    shares already (they add up to 1) or raw scores, which are turned into shares.
    """
    import math
    out = []
    for row in scores:
        total = sum(row)
        if all(value >= 0 for value in row) and abs(total - 1) < 0.05:
            out.append(row[hair])
            continue
        top = max(row)
        weights = [math.exp(value - top) for value in row]
        out.append(weights[hair] / sum(weights))
    return out


def main():
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from segment import image_size, serve
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('input', type=Path, nargs='?')
    parser.add_argument('output', type=Path, nargs='?')
    parser.add_argument('--serve', action='store_true', help='Answer frames on stdin with masks on stdout')
    parser.add_argument('--model', type=Path, default=DEFAULT_MODEL)
    args = parser.parse_args()
    if args.serve == bool(args.input) or bool(args.input) != bool(args.output):
        parser.error('Give INPUT and OUTPUT, or --serve alone.')
    try:
        import numpy
        from ai_edge_litert.interpreter import Interpreter
    except ImportError:
        sys.exit('The LiteRT runtime is missing. Run tools/setup-hair-mask and use runtime/face-landmarks/venv/bin/python.')
    if not args.model.is_file():
        sys.exit(f'Model not found: {args.model}. Run tools/setup-hair-mask.')
    # Two threads: the model takes some 65 ms on one, and the frame waits for nothing else.
    interpreter = Interpreter(model_path=str(args.model), num_threads=2)
    interpreter.allocate_tensors()
    model_input, model_output = interpreter.get_input_details()[0], interpreter.get_output_details()[0]
    shape = [int(value) for value in model_input['shape']]
    if len(shape) != 4 or shape[3] != 3 or int(model_output['shape'][-1]) <= HAIR:
        sys.exit('Expected a model with one (batch, height, width, 3) image input and a class map as output.')
    height, width = shape[1], shape[2]

    def infer(raw):
        pixels = numpy.frombuffer(raw, numpy.uint8).reshape(1, height, width, 3).astype(numpy.float32) / 255.0
        interpreter.set_tensor(model_input['index'], pixels)
        interpreter.invoke()
        scores = interpreter.get_tensor(model_output['index'])[0]
        scores = numpy.exp(scores - scores.max(-1, keepdims=True))
        share = scores[..., HAIR] / scores.sum(-1)
        return (numpy.clip(share, 0, 1) * 255).astype(numpy.uint8)

    if args.serve:
        try:
            serve(lambda raw: infer(raw).tobytes(), (width, height), sys.stdin.buffer, sys.stdout.buffer)
        except BrokenPipeError:
            pass
        return 0
    try:
        frame = image_size(args.input)
    except (OSError, ValueError, subprocess.CalledProcessError):
        sys.exit(f'Could not read {args.input}')
    raw = subprocess.run(['ffmpeg', '-loglevel', 'error', '-i', str(args.input), '-vf',
                          f'scale={width}:{height}:flags=bilinear', '-pix_fmt', 'rgb24', '-frames:v', '1', '-f',
                          'rawvideo', 'pipe:1'], capture_output=True, check=True).stdout
    mask = infer(raw)
    subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'gray', '-video_size',
                    f'{width}x{height}', '-i', 'pipe:0', '-vf', f'scale={frame[0]}:{frame[1]}:flags=bilinear',
                    '-frames:v', '1', '-update', '1', str(args.output)], input=mask.tobytes(), check=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
