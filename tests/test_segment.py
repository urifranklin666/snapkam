import io
import unittest
from tools.segment import model_size, normalize, read_exact, serve


class SegmentTests(unittest.TestCase):
    def test_fixed_model_input_is_used_as_is(self):
        self.assertEqual(model_size(['batch_size', 3, 144, 256], (1280, 720)), (256, 144))

    def test_free_model_input_follows_the_frame_in_steps_of_32(self):
        self.assertEqual(model_size(['batch_size', 3, 'height', 'width'], (1280, 720)), (896, 512))
        self.assertEqual(model_size(['batch_size', 3, 'height', 'width'], (720, 1280)), (512, 896))
        self.assertEqual(model_size([1, 3, None, None], (640, 480)), (672, 512))

    def test_a_frame_without_size_is_rejected(self):
        with self.assertRaises(ValueError):
            model_size([1, 3, None, None], (0, 720))

    def test_normalization_ranges(self):
        self.assertEqual(normalize([0, 255], 'unit'), [0.0, 1.0])
        self.assertEqual(normalize([0, 255], 'symmetric'), [-1.0, 1.0])
        with self.assertRaises(ValueError):
            normalize([0], 'other')

    def test_serving_announces_the_size_and_answers_each_frame(self):
        source = io.BytesIO(bytes(range(12)) + bytes(range(100, 112)) + b'cut')
        sink = io.BytesIO()
        answered = serve(lambda frame: frame[::3], (2, 2), source, sink)
        self.assertEqual(answered, 2)  # the incomplete third frame is dropped
        self.assertEqual(sink.getvalue(), b'2 2\n' + bytes([0, 3, 6, 9]) + bytes([100, 103, 106, 109]))

    def test_serving_rejects_a_mask_of_the_wrong_size(self):
        with self.assertRaises(ValueError):
            serve(lambda frame: b'x', (2, 2), io.BytesIO(bytes(12)), io.BytesIO())

    def test_read_exact_joins_short_reads(self):
        class Trickle(io.BytesIO):
            def read(self, count=-1):
                return super().read(min(count, 2))
        self.assertEqual(read_exact(Trickle(b'abcdef'), 5), b'abcde')
        self.assertIsNone(read_exact(Trickle(b'abc'), 5))


if __name__ == '__main__':
    unittest.main()
