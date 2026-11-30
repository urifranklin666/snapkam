import unittest
from tools.hair_mask import HAIR, hair_share


class HairMaskTests(unittest.TestCase):
    def test_shares_are_used_as_they_are(self):
        self.assertEqual(hair_share([[0.7, 0.2, 0.1, 0, 0, 0], [0, 1, 0, 0, 0, 0]]), [0.2, 1])

    def test_raw_scores_become_shares(self):
        equal, sure = hair_share([[2.0] * 6, [-5, 9, -5, -5, -5, -5]])
        self.assertAlmostEqual(equal, 1 / 6)
        self.assertGreater(sure, 0.999)

    def test_large_scores_do_not_overflow(self):
        self.assertAlmostEqual(hair_share([[1000, 1000, 0, 0, 0, 0]])[0], 0.5)

    def test_hair_is_the_second_class(self):
        self.assertEqual(HAIR, 1)


if __name__ == '__main__':
    unittest.main()
