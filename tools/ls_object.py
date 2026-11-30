#!/usr/bin/env python3
"""Read the container of the original client's serialized objects (TrackingData/*.bin).

Worked out from the client's loader. A file is 'S', a 4-byte seed, then one
value. Tags, names and counts are XORed with a keystream from the seed; each
object's own payload, which follows its properties, is stored plainly and
has a layout that depends on its class.

    value   := 'n'                        nothing
             | 'r' u32                    an earlier object, by index
             | 's' name                   a string
             | 'o' name item* 'e' ...     an object of class `name`
    item    := 'p' name name value        a property: owner class, property name
    name    := varint length, then that many scrambled bytes of packed text

This module reads values up to the first object payload and reports where
it starts; payload layouts are per class.
"""
import struct
import sys

MASK = 0xFFFFFFFF


class Reader:
    def __init__(self, data):
        if data[:1] != b'S':
            raise ValueError('Not a scrambled object file')
        self.data = data
        self.state = struct.unpack_from('<I', data, 1)[0]
        self.position = 5

    def step(self):
        x = self.state
        x ^= (x << 5) & MASK
        x ^= x >> 17
        x ^= (x << 13) & MASK
        self.state = x
        return x

    def byte(self):
        value = self.data[self.position] ^ (self.step() & 0xFF)
        self.position += 1
        return value

    def u32(self):
        value = struct.unpack_from('<I', self.data, self.position)[0] ^ self.step()
        self.position += 4
        return value

    def varint(self):
        value = shift = 0
        while True:
            b = self.data[self.position]
            self.position += 1
            value |= (b & 0x7F) << shift
            if b < 0x80:
                return value
            shift += 7

    def name(self):
        length = self.varint()
        raw = bytearray(self.data[self.position:self.position + length])
        self.position += length
        x = self.step()
        for start in range(0, length, 4):
            x ^= (x << 17) & MASK
            x ^= x >> 15
            x ^= (x << 20) & MASK
            for k, b in enumerate(raw[start:start + 4]):
                raw[start + k] = b ^ ((x >> (8 * k)) & 0xFF)
        return unpack_text(bytes(raw))


def letter(code):
    if code < 0x1A:
        return code + 0x61
    if code < 0x34:
        return code + 0x27
    if code <= 0x44:
        return code - 4
    if code < 0x75:
        return code - 0x45
    if code < 0x7B:
        return code - 0x1A
    return code


def unpack_text(raw):
    """Packed text: per character a count of zero bits ended by a one (the high part), then six low bits."""
    if not raw:
        return ''
    odd = raw[0] & 1
    current, bits, position = raw[0] >> 1, 7, 1
    out = []
    while True:
        # High part.
        if current == 0:
            count = bits
            while True:
                if position >= len(raw):
                    current = None
                    break
                b = raw[position]
                position += 1
                if b:
                    zeros = (b & -b).bit_length() - 1
                    high = count + zeros
                    b >>= zeros
                    bits = 7 - zeros
                    break
                count += 8
            if current is None:
                break
        else:
            zeros = (current & -current).bit_length() - 1
            b = current >> zeros
            high = zeros
            bits = bits - zeros - 1
        current = b >> 1
        if high >= 0x17:
            if position >= len(raw):
                break
            nxt = raw[position]
            position += 1
            if bits == 0:
                high = nxt
            else:
                high = (current | (nxt << bits)) & 0xFF
                current = nxt >> (8 - bits)
        # Six low bits.
        if bits < 6:
            if position >= len(raw):
                break
            nxt = raw[position]
            position += 1
            low = (current | (nxt << bits)) & 0xFF
            current = nxt >> (6 - bits)
            bits += 2
        else:
            low = current
            current >>= 6
            bits -= 6
        out.append(letter((low & 0x3F) | (high << 6)))
    if (len(out) & 1) != odd and out:
        out.pop()
    return ''.join(chr(c) for c in out)


def read_head(reader, depth=0, log=print):
    """Reads one value's tags and names. Stops at the first object payload."""
    tag = chr(reader.byte())
    pad = '  ' * depth
    if tag == 'n':
        log(pad + 'null')
        return True
    if tag == 'r':
        log(pad + 'ref %d' % reader.u32())
        return True
    if tag == 's':
        log(pad + 'string %r' % reader.name())
        return True
    if tag != 'o':
        raise ValueError('Unknown tag %r at %d' % (tag, reader.position - 1))
    log(pad + 'object %s' % reader.name())
    while True:
        tag = chr(reader.byte())
        if tag == 'e':
            log(pad + '  end of properties at %d (0x%x)' % (reader.position, reader.position))
            return False
        if tag != 'p':
            raise ValueError('Unknown item tag %r at %d' % (tag, reader.position - 1))
        owner, name = reader.name(), reader.name()
        log(pad + '  property %s.%s' % (owner, name))
        if not read_head(reader, depth + 2, log):
            return False


if __name__ == '__main__':
    for path in sys.argv[1:]:
        print(path)
        try:
            read_head(Reader(open(path, 'rb').read()))
        except (ValueError, IndexError) as problem:
            print('  stopped:', problem)
