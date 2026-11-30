#!/usr/bin/env python3
"""Receive the virtual camera's BGR24 stream on loopback."""
import argparse
import socket
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument('--device', help='A dedicated V4L2 loopback output device')
    target.add_argument('--frame', help='Save one frame as a PNG for validation')
    parser.add_argument('--size', choices=('640x360', '1280x720', '1920x1080'), default='640x360')
    args = parser.parse_args()
    with socket.socket() as listener:
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind(('127.0.0.1', 5648))
        listener.listen(1)
        print('Output sink listening on 127.0.0.1:5648', flush=True)
        connection, _ = listener.accept()
        with connection:
            command = ['ffmpeg', '-hide_banner', '-loglevel', 'warning', '-f', 'rawvideo',
                       '-probesize', '32', '-analyzeduration', '0', '-pixel_format', 'bgr24',
                       '-video_size', args.size, '-framerate', '30', '-i', 'pipe:0']
            if args.frame:
                command += ['-vf', 'vflip', '-frames:v', '1', '-update', '1', '-y', args.frame]
            else:
                command += ['-vf', 'vflip', '-threads', '1', '-fps_mode', 'passthrough', '-pix_fmt',
                            'yuyv422', '-f', 'v4l2', args.device]
            child = subprocess.Popen(command, stdin=subprocess.PIPE)
            try:
                while data := connection.recv(262144):
                    child.stdin.write(data)
            except (BrokenPipeError, ConnectionResetError):
                pass
            finally:
                child.stdin.close()
                try:
                    child.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    child.terminate()
                    child.wait(timeout=5)
            if child.returncode:
                raise SystemExit(child.returncode)


if __name__ == '__main__':
    main()
