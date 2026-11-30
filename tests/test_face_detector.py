import io
import struct
import unittest
from tools.face_detector import FACES, FIELDS, decode, grid_anchors, overlap, pack_answer, serve, strongest


class FaceDetectorTests(unittest.TestCase):
    def test_anchors_are_cell_centers_row_by_row(self):
        self.assertEqual(grid_anchors(2), [(0.25, 0.25), (0.75, 0.25), (0.25, 0.75), (0.75, 0.75)])

    def test_decoding_adds_the_anchor_and_skips_low_scores(self):
        anchors = grid_anchors(2)
        regressors = [0.0] * 64
        regressors[16:24] = [10, -5, 40, 50, 2, 3, 12, 3]  # second anchor, center (144, 48) of 192
        faces = decode(regressors, [-3.0, 2.0, -9.0, -0.1], anchors, 192)
        self.assertEqual(len(faces), 1)
        self.assertEqual(faces[0][:8], (154, 43, 40, 50, 146, 51, 156, 51))
        self.assertAlmostEqual(faces[0][8], 0.8808, places=3)

    def test_overlapping_weaker_faces_are_dropped(self):
        a = (50, 50, 40, 40, 0, 0, 0, 0, 0.9)
        b = (55, 52, 40, 40, 0, 0, 0, 0, 0.7)
        c = (150, 50, 40, 40, 0, 0, 0, 0, 0.6)
        self.assertGreater(overlap(a, b), 0.5)
        self.assertEqual(overlap(a, c), 0.0)
        self.assertEqual(strongest([b, c, a]), [a, c])
        self.assertEqual(strongest([b, c, a], limit=1), [a])

    def test_answer_has_a_fixed_size_and_zero_padding(self):
        answer = pack_answer([(1, 2, 3, 4, 5, 6, 7, 8, 0.5)])
        values = struct.unpack(f'<{FACES * FIELDS}f', answer)
        self.assertEqual(values[:9], (1, 2, 3, 4, 5, 6, 7, 8, 0.5))
        self.assertEqual(set(values[9:]), {0.0})

    def test_serving_announces_and_answers_each_picture(self):
        sink = io.BytesIO()
        answered = serve(lambda picture: [], 2, io.BytesIO(bytes(12) * 2 + b'cut'), sink)
        self.assertEqual(answered, 2)
        self.assertEqual(sink.getvalue(), f'2 {FACES}\n'.encode() + bytes(FACES * FIELDS * 4) * 2)


if __name__ == '__main__':
    unittest.main()
