import io
import unittest
from bridge.capture import FRAME_BYTES, LatestFrame, collect_frames, supports_mjpeg


class CaptureTests(unittest.TestCase):
    def test_slow_consumer_receives_newest_not_backlog(self):
        latest = LatestFrame()
        latest.publish(b'first')
        previous, frame, _ = latest.newest(0)
        self.assertEqual(frame, b'first')
        for index in range(100):
            latest.publish(str(index).encode())
        generation, frame, age = latest.newest(previous)
        self.assertEqual(generation, 101)
        self.assertEqual(frame, b'99')
        self.assertLess(age, 0.1)

    def test_partial_frame_is_not_published(self):
        latest = LatestFrame()
        collect_frames(io.BytesIO(b'a' * FRAME_BYTES + b'incomplete'), latest)
        generation, frame, _ = latest.newest(0)
        self.assertEqual(generation, 1)
        self.assertEqual(len(frame), FRAME_BYTES)
        with self.assertRaises(EOFError):
            latest.newest(generation)

    def test_timeout_does_not_replay_stale_frame(self):
        latest = LatestFrame()
        latest.publish(b'frame')
        with self.assertRaises(EOFError):
            latest.newest(1, timeout=0.01)

    def test_compressed_capture_requires_supported_size(self):
        self.assertTrue(supports_mjpeg("[0]: 'MJPG'\n Size: Discrete 640x480"))
        self.assertFalse(supports_mjpeg("[0]: 'MJPG'\n Size: Discrete 1920x1080\n[1]: 'YUYV'\n Size: Discrete 640x480"))
        self.assertFalse(supports_mjpeg("[0]: 'YUYV'\n Size: Discrete 640x480"))
        formats = "[0]: 'MJPG'\n Size: Discrete 1920x1080\n[1]: 'YUYV'\n Size: Discrete 1280x720"
        self.assertTrue(supports_mjpeg(formats, '1920x1080'))
        self.assertFalse(supports_mjpeg(formats, '1280x720'))

    def test_collects_a_complete_hd_frame(self):
        frame_bytes = 1920 * 1080 * 2
        latest = LatestFrame()
        collect_frames(io.BytesIO(b'a' * frame_bytes + b'incomplete'), latest, frame_bytes)
        generation, frame, _ = latest.newest(0)
        self.assertEqual((generation, len(frame)), (1, frame_bytes))
