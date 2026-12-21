#!/usr/bin/env python3
"""Rasterize a synthetic quad and check the snapshot."""
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


BACKGROUND = (28, 34, 42)
RED = (255, 0, 0)


def read_bmp(path):
    data = Path(path).read_bytes()
    pixel_offset = struct.unpack_from('<I', data, 10)[0]
    width, height, planes, bits, compression = struct.unpack_from('<iiHHI', data, 18)
    if (planes, bits, compression) != (1, 24, 0):
        raise AssertionError('expected a 24-bit BMP, got %s' %
                             ((width, height, planes, bits, compression),))
    stride = (width * 3 + 3) & ~3
    rows = []
    for y in range(height):
        start = pixel_offset + (height - 1 - y) * stride
        row = data[start:start + width * 3]
        rows.append([tuple(reversed(row[x:x + 3])) for x in range(0, width * 3, 3)])
    return rows


def main():
    viewer = sys.argv[1]
    obj = """v -1 -1 0
v 1 -1 0
v 1 1 0
v -1 1 0
mtllib quad.mtl
usemtl red
f 1 2 3 4
"""
    mtl = "newmtl red\nKd 1 0 0\n"
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        (root / 'quad.obj').write_text(obj)
        (root / 'quad.mtl').write_text(mtl)
        snapshot = root / 'quad.bmp'
        subprocess.run([viewer, str(root / 'quad.obj'), '--size', '64x48',
                        '--snapshot', str(snapshot)], check=True)
        rows = read_bmp(snapshot)
    if rows[0][0] != BACKGROUND:
        raise AssertionError('corner pixel %s is not the background' % (rows[0][0],))
    cx, cy = 32, 24
    if rows[cy][cx] != RED:
        raise AssertionError('centre pixel %s is not red' % (rows[cy][cx],))


if __name__ == '__main__':
    main()
