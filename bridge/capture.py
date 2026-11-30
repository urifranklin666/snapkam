#!/usr/bin/env python3
"""Serve the newest V4L2 frame on demand, without accumulating a video queue."""
import argparse
import re
import socket
import subprocess
import threading
import time

FRAME_BYTES = 640 * 480 * 2


class LatestFrame:
    def __init__(self):
        self.condition = threading.Condition()
        self.generation = 0
        self.frame = None
        self.timestamp = 0
        self.closed = False

    def publish(self, frame):
        with self.condition:
            self.frame = frame
            self.timestamp = time.monotonic()
            self.generation += 1
            self.condition.notify_all()

    def close(self):
        with self.condition:
            self.closed = True
            self.condition.notify_all()

    def newest(self, previous, timeout=5):
        with self.condition:
            ready = self.condition.wait_for(
                lambda: self.generation > previous or self.closed, timeout)
            if not ready or self.generation <= previous:
                raise EOFError('Camera stopped delivering frames')
            return self.generation, self.frame, time.monotonic() - self.timestamp


def collect_frames(stream, latest, frame_bytes=FRAME_BYTES):
    try:
        while True:
            frame = stream.read(frame_bytes)
            if len(frame) != frame_bytes:
                break
            latest.publish(frame)
    finally:
        latest.close()


def camera_format(device, size):
    try:
        result = subprocess.run(['v4l2-ctl', '-d', device, '--list-formats-ext'],
                                capture_output=True, text=True, timeout=3)
        return supports_mjpeg(result.stdout, size)
    except (OSError, subprocess.TimeoutExpired):
        return False


def supports_mjpeg(capabilities, size='640x480'):
    blocks = re.split(r"\[\d+\]:", capabilities)
    return any("'MJPG'" in block and re.search(rf'\b{size}\b', block) for block in blocks)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--device', default='/dev/video0')
    parser.add_argument('--test-pattern', action='store_true')
    parser.add_argument('--size', choices=('640x480', '1280x720', '1920x1080'), default='640x480')
    args = parser.parse_args()
    width, height = map(int, args.size.split('x'))
    frame_bytes = width * height * 2
    compressed = not args.test_pattern and camera_format(args.device, args.size)
    format_args = ['-input_format', 'mjpeg'] if compressed else []
    print('Capture format: ' + ('MJPEG' if compressed else 'raw/test pattern'), flush=True)
    input_args = (['-re', '-f', 'lavfi', '-i', f'testsrc2=size={args.size}:rate=30'] if args.test_pattern
                  else ['-use_wallclock_as_timestamps', '1', '-f', 'v4l2', '-framerate', '30',
                        '-video_size', args.size, *format_args, '-i', args.device])
    with socket.socket() as listener:
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind(('127.0.0.1', 5647))
        listener.listen(2)
        print('Camera bridge listening on 127.0.0.1:5647 (latest frame on demand)', flush=True)
        while True:
            connection, _ = listener.accept()
            with connection:
                connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                connection.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 65536)
                child = subprocess.Popen(['ffmpeg', '-hide_banner', '-loglevel', 'warning', *input_args,
                                          '-an', '-vf', f'scale={width}:{height}', '-pix_fmt', 'yuyv422', '-threads', '1',
                                          '-fps_mode', 'passthrough', '-f', 'rawvideo', 'pipe:1'], stdout=subprocess.PIPE)
                latest = LatestFrame()
                collector = threading.Thread(target=collect_frames, args=(child.stdout, latest, frame_bytes),
                                             daemon=True)
                collector.start()
                generation, served = 0, 0
                try:
                    while connection.recv(1):
                        generation, frame, age = latest.newest(generation)
                        connection.sendall(frame)
                        served += 1
                        if served % 150 == 1:
                            print(f'Served frame {generation}; capture age {age * 1000:.1f} ms', flush=True)
                except (BrokenPipeError, ConnectionResetError, EOFError) as error:
                    print(f'Camera connection ended: {error}', flush=True)
                finally:
                    child.terminate()
                    try:
                        child.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        child.kill()
                        child.wait()
                    collector.join(timeout=5)
                    child.stdout.close()


if __name__ == '__main__':
    main()
