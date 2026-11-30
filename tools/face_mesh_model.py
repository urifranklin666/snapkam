#!/usr/bin/env python3
"""Decode the original client's face mesh model: CoreResources.bundle/TrackingData/Mesh_V3/FaceMeshModel.bin.

The file is a serialized LS::MeshModel (container: tools/ls_object.py). Its
payload, worked out from the client's readers:

    varints: version, 3, vertex count, expression count, identity count
    LS::Math::AffineTransform: varints version, kind, rows, columns; a
        rows x columns matrix of half floats, row by row (rows = 3 per
        vertex, columns = expressions + identities); when version is 1,
        `rows` more half floats: the average shape
    expression names
    LS::MeshTopology: varint version; a list of varints (the position
        vertex each extra texture vertex repeats); triangle corners as
        varints (indices of texture vertices); texture coordinates as
        pairs of floats; part names; where each part's corners end

A vertex is average + matrix . (expression weights, identity weights), in
centimetres in head space (x right, y up, z toward the camera).

    python3 tools/face_mesh_model.py FILE              print a summary
    python3 tools/face_mesh_model.py FILE OUT.json     also write the average mesh

The decoded model belongs to the client's files: keep it local.
"""
import json
import struct
import sys

import ls_object


def half(bits):
    """One half float, as the client converts it."""
    sign = -1.0 if bits & 0x8000 else 1.0
    exponent = (bits >> 10) & 0x1F
    mantissa = bits & 0x3FF
    if exponent == 0x1F:
        return sign * float('inf') if mantissa == 0 else float('nan')
    packed = (mantissa << 13) | ((exponent + 0x70) << 23 if exponent else 0)
    return sign * struct.unpack('<f', struct.pack('<I', packed))[0]


def decode(data, with_matrix=False):
    """Returns the model as a dict. The matrix (large) is left out unless asked for."""
    reader = ls_object.Reader(data)
    quiet = lambda line: None

    def open_object(name):
        lines = []
        ls_object.read_head(reader, log=lines.append)
        if not lines or lines[0].strip() != 'object ' + name:
            raise ValueError('Expected %s, found %s' % (name, lines[:1]))

    def halves(count):
        values = [half(v) for v in struct.unpack_from('<%dH' % count, data, reader.position)]
        reader.position += 2 * count
        return values

    def text():
        length = reader.varint()
        value = data[reader.position:reader.position + length].decode()
        reader.position += length
        return value

    open_object('LS::MeshModel')
    version, dimensions, vertex_count, expressions, identities = (reader.varint() for _ in range(5))
    if version != 0 or dimensions != 3:
        raise ValueError('Unsupported mesh model version %d with %d dimensions' % (version, dimensions))
    open_object('LS::Math::AffineTransform')
    transform_version, kind, rows, columns = (reader.varint() for _ in range(4))
    if kind != 1 or rows != 3 * vertex_count or columns != expressions + identities:
        raise ValueError('Unsupported transform: kind %d, %d x %d' % (kind, rows, columns))
    matrix_at = reader.position
    matrix = halves(rows * columns) if with_matrix else None
    reader.position = matrix_at + 2 * rows * columns
    if transform_version != 1:
        raise ValueError('The average shape is stored in a way that is not supported (transform version %d)' % transform_version)
    average = halves(rows)
    names = [text() for _ in range(reader.varint())]
    open_object('LS::MeshTopology')
    if reader.varint() != 0:
        raise ValueError('Unsupported topology version')
    repeats = [reader.varint() for _ in range(reader.varint())]
    corners = [reader.varint() for _ in range(reader.varint())]
    count = reader.varint()
    flat = struct.unpack_from('<%df' % (2 * count), data, reader.position)
    reader.position += 8 * count
    parts = [text() for _ in range(reader.varint())]
    ends = [reader.varint() for _ in parts]
    if count != vertex_count + len(repeats) or len(corners) % 3 or (corners and max(corners) >= count):
        raise ValueError('The topology does not fit the model')
    if reader.position != len(data):
        raise ValueError('%d bytes left over' % (len(data) - reader.position))
    return {
        'vertexCount': vertex_count, 'expressions': names, 'identityCount': identities,
        'average': [average[i:i + 3] for i in range(0, rows, 3)],
        'matrix': matrix, 'columns': columns,
        # Texture vertex i is position vertex i, or repeats[i - vertexCount] for the extra ones.
        'repeats': repeats,
        'triangles': [corners[i:i + 3] for i in range(0, len(corners), 3)],
        'coordinates': [flat[i:i + 2] for i in range(0, 2 * count, 2)],
        'parts': [{'name': name, 'end': end // 3} for name, end in zip(parts, ends)],
    }


if __name__ == '__main__':
    model = decode(open(sys.argv[1], 'rb').read())
    print('%d vertices, %d texture vertices, %d triangles' % (model['vertexCount'], len(model['coordinates']), len(model['triangles'])))
    print('%d expressions (%s ...), %d identity shapes' % (len(model['expressions']), ', '.join(model['expressions'][:4]), model['identityCount']))
    print('parts:', ', '.join('%s to triangle %d' % (part['name'], part['end']) for part in model['parts']))
    if len(sys.argv) > 2:
        del model['matrix']
        json.dump(model, open(sys.argv[2], 'w'))
