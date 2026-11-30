#!/usr/bin/env python3
"""Write a person mask for an image: white where a person is, black elsewhere.

The mask stands in for the engine's body segmentation texture. Pass it to the
native renderer as `--segmentation-mask body=MASK.png`; it also serves as the
complement of a background mask.

Run tools/setup-segmentation once, then:
    runtime/segmentation/venv/bin/python tools/segment.py INPUT.png MASK.png

The default model is MediaPipe selfie segmentation (landscape), which takes RGB
in 0..1. For a model that takes RGB in -1..1 (MODNet, for example) add
`--normalize symmetric`. Images are read and written with ffmpeg.

For a live camera the model stays loaded in one process:
    runtime/segmentation/venv/bin/python tools/segment.py --serve
It first writes a line "WIDTH HEIGHT" to stdout, the frame size it wants.
Then, until stdin ends, it reads one frame of WIDTH*HEIGHT*3 bytes (RGB, top
row first) and writes back WIDTH*HEIGHT bytes, the mask for that frame.
`snapkam --gpu-engine` starts it this way by itself.
"""
import argparse
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_MODEL = ROOT / 'runtime/segmentation/selfie-landscape.onnx'


def model_size(shape, frame, step=32, short_side=512):
    """Returns (width, height) to feed a model whose input shape is (batch, 3, height, width).

    Fixed dimensions are used as they are. Free ones follow the frame's shape
    with the short side near `short_side`, rounded to a multiple of `step`.
    """
    height, width = shape[2], shape[3]
    if isinstance(height, int) and isinstance(width, int) and height > 0 and width > 0:
        return width, height
    frame_width, frame_height = frame
    if frame_width <= 0 or frame_height <= 0:
        raise ValueError('The frame has no size')
    scale = short_side / min(frame_width, frame_height)
    rounded = lambda value: max(step, int(round(value * scale / step)) * step)
    return rounded(frame_width), rounded(frame_height)


def normalize(pixels, mode):
    """Maps byte values 0..255 to the range a model expects."""
    if mode == 'unit':
        return [value / 255.0 for value in pixels]
    if mode == 'symmetric':
        return [value / 127.5 - 1.0 for value in pixels]
    raise ValueError(f'Unknown normalization {mode}')


def read_exact(source, count):
    """Reads `count` bytes, or returns None when the stream ends first."""
    data = bytearray()
    while len(data) < count:
        chunk = source.read(count - len(data))
        if not chunk:
            return None
        data += chunk
    return bytes(data)


def serve(infer, size, source, sink):
    """Answers frames from `source` with masks on `sink` until `source` ends.

    `infer` maps the RGB bytes of one frame to its mask bytes. Returns the
    number of frames answered.
    """
    width, height = size
    sink.write(f'{width} {height}\n'.encode())
    sink.flush()
    answered = 0
    while True:
        frame = read_exact(source, width * height * 3)
        if frame is None:
            return answered
        mask = infer(frame)
        if len(mask) != width * height:
            raise ValueError('The model returned a mask of another size than its input')
        sink.write(mask)
        sink.flush()
        answered += 1


def image_size(path):
    result = subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v:0', '-show_entries', 'stream=width,height',
                             '-of', 'csv=p=0', str(path)], capture_output=True, text=True, check=True)
    width, height = result.stdout.strip().split(',')[:2]
    return int(width), int(height)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('input', type=Path, nargs='?')
    parser.add_argument('output', type=Path, nargs='?')
    parser.add_argument('--serve', action='store_true', help='Answer frames on stdin with masks on stdout')
    parser.add_argument('--model', type=Path, default=DEFAULT_MODEL)
    parser.add_argument('--normalize', choices=('unit', 'symmetric'), default='unit')
    args = parser.parse_args()
    if args.serve == bool(args.input) or bool(args.input) != bool(args.output):
        parser.error('Give INPUT and OUTPUT, or --serve alone.')
    try:
        import numpy
        import onnxruntime
    except ImportError:
        sys.exit('ONNX Runtime is missing. Run tools/setup-segmentation and use runtime/segmentation/venv/bin/python.')
    if not args.model.is_file():
        sys.exit(f'Model not found: {args.model}. Run tools/setup-segmentation.')
    frame = (1280, 720)  # shapes a free-size model while serving
    if not args.serve:
        try:
            frame = image_size(args.input)
        except (OSError, ValueError, subprocess.CalledProcessError):
            sys.exit(f'Could not read {args.input}')
    settings = onnxruntime.SessionOptions()
    if args.serve:
        # One thread is as fast for this small model and leaves the cores to the face tracker.
        settings.intra_op_num_threads = 1
    session = onnxruntime.InferenceSession(str(args.model), settings, providers=['CPUExecutionProvider'])
    model_input = session.get_inputs()[0]
    if len(model_input.shape) != 4 or model_input.shape[1] != 3:
        sys.exit('Expected a model with one (batch, 3, height, width) image input.')
    width, height = model_size(model_input.shape, frame)

    def infer(raw):
        pixels = numpy.frombuffer(raw, numpy.uint8).reshape(height, width, 3).astype(numpy.float32)
        pixels = pixels / 255.0 if args.normalize == 'unit' else pixels / 127.5 - 1.0
        scores = session.run(None, {model_input.name: pixels.transpose(2, 0, 1)[None]})[0]
        scores = scores.reshape(scores.shape[-2], scores.shape[-1])
        return (numpy.clip(scores, 0, 1) * 255).astype(numpy.uint8)

    if args.serve:
        try:
            serve(lambda raw: infer(raw).tobytes(), (width, height), sys.stdin.buffer, sys.stdout.buffer)
        except BrokenPipeError:
            pass
        return 0
    raw = subprocess.run(['ffmpeg', '-loglevel', 'error', '-i', str(args.input), '-vf',
                          f'scale={width}:{height}:flags=bilinear', '-pix_fmt', 'rgb24', '-frames:v', '1', '-f',
                          'rawvideo', 'pipe:1'], capture_output=True, check=True).stdout
    mask = infer(raw)
    subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'gray', '-video_size',
                    f'{mask.shape[1]}x{mask.shape[0]}', '-i', 'pipe:0', '-vf',
                    f'scale={frame[0]}:{frame[1]}:flags=bilinear', '-frames:v', '1', '-update', '1', str(args.output)],
                   input=mask.tobytes(), check=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
