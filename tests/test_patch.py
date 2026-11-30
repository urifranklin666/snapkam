import struct
import unittest
import zlib
from tools.patch import apply_bps


def number(value):
    result = bytearray()
    while True:
        byte = value & 127
        value >>= 7
        if not value:
            return result + bytes([byte | 128])
        result.append(byte)
        value -= 1


def patch(source, target, instructions, metadata=b''):
    result = b'BPS1' + number(len(source)) + number(len(target)) + number(len(metadata)) + metadata + instructions
    result += struct.pack('<II', zlib.crc32(source), zlib.crc32(target))
    return result + struct.pack('<I', zlib.crc32(result))


class PatchTests(unittest.TestCase):
    def test_all_operations_and_metadata(self):
        source = b'ABCDEF'
        target = b'ABxDEFABxDEFABxDEF'
        # Read AB, literal x, relative source copy DEF, overlapping target copy.
        instructions = number(4) + number(1) + b'x' + number(10) + number(6) + number(47) + number(0)
        self.assertEqual(apply_bps(source, patch(source, target, instructions, b'meta')), target)

    def test_reject_wrong_source(self):
        fixture = patch(b'A', b'A', number(0))
        with self.assertRaisesRegex(ValueError, 'CRC'):
            apply_bps(b'B', fixture)

    def test_reject_damaged_patch(self):
        fixture = bytearray(patch(b'A', b'A', number(0)))
        fixture[5] ^= 1
        with self.assertRaisesRegex(ValueError, 'CRC'):
            apply_bps(b'A', fixture)

    def test_reject_target_corruption(self):
        fixture = patch(b'A', b'B', number(0))
        with self.assertRaisesRegex(ValueError, 'Target CRC'):
            apply_bps(b'A', fixture)
