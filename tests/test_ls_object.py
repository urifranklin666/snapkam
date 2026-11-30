import struct
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))

import face_mesh_model
import ls_object

MASK = 0xFFFFFFFF


class Writer:
    """Writes the container the way the reader expects it, for round trips."""

    def __init__(self, seed):
        self.state = seed
        self.out = bytearray(b'S' + struct.pack('<I', seed))

    def step(self):
        x = self.state
        x ^= (x << 5) & MASK
        x ^= x >> 17
        x ^= (x << 13) & MASK
        self.state = x
        return x

    def tag(self, letter):
        self.out.append(ord(letter) ^ (self.step() & 0xFF))

    def varint(self, value):
        while value >= 0x80:
            self.out.append((value & 0x7F) | 0x80)
            value >>= 7
        self.out.append(value)

    def name(self, text):
        # Letters and digits only: each is a one bit, then six bits, low bit first.
        bits = [len(text) & 1]
        for character in text:
            code = ord(character)
            value = code - 0x61 if code >= 0x61 else code - 0x27 if code >= 0x41 else code + 4
            bits.append(1)
            bits.extend((value >> k) & 1 for k in range(6))
        raw = bytearray((len(bits) + 7) // 8)
        for index, bit in enumerate(bits):
            raw[index // 8] |= bit << (index % 8)
        self.varint(len(raw))
        x = self.step()
        for start in range(0, len(raw), 4):
            x ^= (x << 17) & MASK
            x ^= x >> 15
            x ^= (x << 20) & MASK
            for k in range(len(raw[start:start + 4])):
                raw[start + k] ^= (x >> (8 * k)) & 0xFF
        self.out += raw

    def plain(self, text):
        self.varint(len(text))
        self.out += text.encode()


class LsObjectTest(unittest.TestCase):
    def test_names_round_trip(self):
        for text in ('a', 'Zz', 'MeshModel9', 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789'):
            writer = Writer(0x1234ABCD)
            writer.name(text)
            self.assertEqual(ls_object.Reader(bytes(writer.out)).name(), text)

    def test_letters(self):
        self.assertEqual(chr(ls_object.letter(0)), 'a')
        self.assertEqual(chr(ls_object.letter(0x1A)), 'A')
        self.assertEqual(chr(ls_object.letter(0x34)), '0')
        self.assertEqual(chr(ls_object.letter(0x3E)), ':')

    def test_object_head(self):
        writer = Writer(77)
        writer.tag('o')
        writer.name('Thing')
        writer.tag('p')
        writer.name('Thing')
        writer.name('Label')
        writer.tag('s')
        writer.name('hello')
        writer.tag('e')
        lines = []
        reader = ls_object.Reader(bytes(writer.out))
        self.assertFalse(ls_object.read_head(reader, log=lines.append))
        self.assertEqual([line.strip() for line in lines[:3]], ['object Thing', 'property Thing.Label', "string 'hello'"])
        self.assertEqual(reader.position, len(writer.out))

    def test_rejects_other_files(self):
        with self.assertRaises(ValueError):
            ls_object.Reader(b'Xabcd')


class FaceMeshModelTest(unittest.TestCase):
    def test_half_floats(self):
        self.assertEqual(face_mesh_model.half(0x3C00), 1.0)
        self.assertEqual(face_mesh_model.half(0xC000), -2.0)
        self.assertEqual(face_mesh_model.half(0x3800), 0.5)
        self.assertEqual(face_mesh_model.half(0), 0.0)

    def test_real_model_when_present(self):
        path = Path(__file__).resolve().parents[1] / 'Snap Camera/CoreResources.bundle/TrackingData/Mesh_V3/FaceMeshModel.bin'
        if not path.exists():
            self.skipTest('The client is not installed here.')
        model = face_mesh_model.decode(path.read_bytes())
        self.assertEqual(model['vertexCount'], 1313)
        self.assertEqual(len(model['coordinates']), 1313 + len(model['repeats']))
        self.assertEqual(len(model['expressions']), 51)
        self.assertEqual(model['parts'][0]['name'], 'Face')
        self.assertEqual(model['parts'][-1]['end'], len(model['triangles']))
        # The face is symmetric about x = 0 and sits in front of the head's origin.
        xs = [vertex[0] for vertex in model['average']]
        self.assertAlmostEqual(min(xs), -max(xs), places=2)
        self.assertGreater(min(vertex[2] for vertex in model['average']), 0)


if __name__ == '__main__':
    unittest.main()
