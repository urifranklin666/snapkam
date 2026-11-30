#!/usr/bin/env python3
"""Apply upstream BPS with all three CRC checks, then redirect to loopback."""
import argparse
import hashlib
import json
import struct
import zlib
from pathlib import Path


def apply_bps(source, patch):
    if patch[:4] != b'BPS1' or len(patch) < 16:
        raise ValueError('Invalid BPS patch')
    source_crc, target_crc, patch_crc = struct.unpack('<III', patch[-12:])
    if zlib.crc32(patch[:-4]) != patch_crc or zlib.crc32(source) != source_crc:
        raise ValueError('Patch or source CRC mismatch')
    cursor = 4

    def number():
        nonlocal cursor
        value, shift = 0, 1
        while cursor < len(patch) - 12:
            byte = patch[cursor]
            cursor += 1
            value += (byte & 127) * shift
            if byte & 128:
                return value
            shift <<= 7
            value += shift
        raise ValueError('Truncated BPS integer')

    if number() != len(source):
        raise ValueError('Wrong source length')
    size = number()
    metadata_size = number()
    cursor += metadata_size
    out = bytearray()
    relative = [0, 0]
    while len(out) < size:
        instruction = number()
        mode, length = instruction & 3, (instruction >> 2) + 1
        if len(out) + length > size:
            raise ValueError('Target overflow')
        if mode == 0:
            chunk = source[len(out):len(out) + length]
            if len(chunk) != length:
                raise ValueError('Source read overflow')
            out.extend(chunk)
        elif mode == 1:
            if cursor + length > len(patch) - 12:
                raise ValueError('Literal overflow')
            out.extend(patch[cursor:cursor + length])
            cursor += length
        else:
            delta = number()
            index = mode - 2
            relative[index] += -(delta >> 1) if delta & 1 else delta >> 1
            for _ in range(length):
                origin = source if mode == 2 else out
                offset = relative[index]
                if not 0 <= offset < len(origin):
                    raise ValueError('Copy overflow')
                out.append(origin[offset])
                relative[index] += 1
    if cursor != len(patch) - 12 or zlib.crc32(out) != target_crc:
        raise ValueError('Target CRC or patch length mismatch')
    return bytes(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('patch', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    source = args.source.read_bytes()
    patched = apply_bps(source, args.patch.read_bytes())
    old = b'https://snapchatreverse.jaku.tv'
    new = b'http://127.0.0.1:5645/snaplocal'
    assert len(old) == len(new)
    count = patched.count(old)
    if not count:
        raise ValueError('Preservation endpoint absent from patched target')
    result = patched.replace(old, new)
    for original, replacement in [(b'MF.dll\0', b'sc.dll\0'),
                                  (b'MFReadWrite.dll\0', b'SCReadWrite.dll\0')]:
        if result.count(original) != 1 or len(original) != len(replacement):
            raise ValueError('Unexpected Media Foundation import layout')
        result = result.replace(original, replacement)
    # Exact offsets below are tied to this known 1.21.0 executable.
    if hashlib.sha256(source).hexdigest() != '7b19c690248d74941a8d450a025a8fddd1dec6421f0c80c3ffd8d9cda8a358d6':
        raise ValueError('Unsupported executable for Linux output transport')
    old_pipe = '\\.pipeSnapVirtualCamPipe'.encode('utf-16-le')
    new_pipe = '\\\\.\\pipe\\SnapLinuxOut'.encode('utf-16-le')
    if result.count(old_pipe) != 1 or len(new_pipe) > len(old_pipe):
        raise ValueError('Unexpected legacy pipe layout')
    result = result.replace(old_pipe, new_pipe + b'\0' * (len(old_pipe) - len(new_pipe)))
    result = bytearray(result)
    for offset, before, after in [
        (0x28b97e, bytes.fromhex('744c'), bytes.fromhex('eb4c')),
        (0x28a480, bytes.fromhex('48895c2410'), bytes.fromhex('b001c39090')),
        (0x28a600, bytes.fromhex('4883ec38'), bytes.fromhex('b001c390')),
    ]:
        if result[offset:offset + len(before)] != before:
            raise ValueError(f'Unexpected output transport code at {offset:x}')
        result[offset:offset + len(before)] = after
    with args.output.open('xb') as stream:
        stream.write(result)
    print(json.dumps({'source_sha256': hashlib.sha256(source).hexdigest(),
                      'bps_target_sha256': hashlib.sha256(patched).hexdigest(),
                      'output_sha256': hashlib.sha256(result).hexdigest(),
                      'endpoint_replacements': count}, indent=2))


if __name__ == '__main__':
    main()
