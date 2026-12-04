import io
import struct
import unittest
from tools.face_landmarks import pack_answer, probability, read_exact, serve


class FaceLandmarkTests(unittest.TestCase):
    def test_probability_of_a_logit(self):
        self.assertEqual(probability(0), 0.5)
        self.assertGreater(probability(8), 0.999)
        self.assertEqual(probability(-1000), 0.0)

    def test_answer_is_little_endian_floats_with_the_score_last(self):
        self.assertEqual(pack_answer([1.0, 2.0, 3.0], 0.5), struct.pack('<4f', 1.0, 2.0, 3.0, 0.5))

    def test_serving_announces_and_answers_each_crop(self):
        source = io.BytesIO(bytes(12) + bytes([9] * 12) + b'cut')
        sink = io.BytesIO()
        answered = serve(lambda crop: ([float(crop[0])] * 6, 0.25), 2, 2, source, sink)
        self.assertEqual(answered, 2)  # the incomplete third crop is dropped
        self.assertEqual(sink.getvalue(), b'2 2\n' + struct.pack('<7f', *[0.0] * 6, 0.25) + struct.pack('<7f', *[9.0] * 6, 0.25))

    def test_further_numbers_follow_the_score(self):
        source = io.BytesIO(bytes(12))
        sink = io.BytesIO()
        serve(lambda crop: ([1.0] * 6 + [7.0, 8.0], 0.25), 2, 2, source, sink, extra=2)
        self.assertEqual(sink.getvalue(), b'2 2 2\n' + struct.pack('<9f', *[1.0] * 6, 0.25, 7.0, 8.0))

    def test_another_model_is_announced(self):
        sink = io.BytesIO()
        serve(lambda crop: ([1.0] * 4, 0.5), 2, 1, io.BytesIO(b''), sink, extra=1, model=2)
        self.assertEqual(sink.getvalue(), b'2 1 1 2\n')

    def test_serving_rejects_another_number_of_points(self):
        with self.assertRaises(ValueError):
            serve(lambda crop: ([0.0] * 3, 1.0), 2, 2, io.BytesIO(bytes(12)), io.BytesIO())

    def test_read_exact_reports_a_short_stream(self):
        self.assertIsNone(read_exact(io.BytesIO(b'abc'), 5))
        self.assertEqual(read_exact(io.BytesIO(b'abcdef'), 5), b'abcde')


if __name__ == '__main__':
    unittest.main()
