#!/usr/bin/env python3
"""Pack files that ``unar -k visible`` extracted as MacBinary II.

``hcopy -m`` from hfsutils can then write both forks, the type and the
creator to an HFS volume.  Usage:

    python3 -I tools/macbinary.py SOURCE_DIRECTORY OUTPUT_DIRECTORY
"""
import argparse
import binascii
import os
import struct

APPLEDOUBLE_MAGIC = 0x00051607
RESOURCE_FORK = 2
FINDER_INFO = 9
DATE_1997 = 0xADD00000  # seconds since 1904, constant to keep output stable


def read_appledouble(raw):
    """Return (resource fork, 32 bytes of Finder info)."""
    if len(raw) < 26 or struct.unpack_from('>I', raw)[0] != APPLEDOUBLE_MAGIC:
        raise ValueError('not an AppleDouble file')
    parts = {}
    for i in range(struct.unpack_from('>H', raw, 24)[0]):
        kind, off, size = struct.unpack_from('>III', raw, 26 + 12 * i)
        if off + size > len(raw):
            raise ValueError('truncated AppleDouble file')
        parts[kind] = raw[off:off + size]
    return parts.get(RESOURCE_FORK, b''), parts.get(FINDER_INFO, b'')


def pack(name, data, resources=b'', finder=b''):
    encoded = name.encode('mac_roman')
    if not 0 < len(encoded) < 32:
        raise ValueError('name does not fit an HFS volume: %r' % name)
    finder = finder[:16].ljust(16, b'\0') if finder else b'????????' + bytes(8)
    header = bytearray(128)
    header[1] = len(encoded)
    header[2:2 + len(encoded)] = encoded
    header[65:73] = finder[:8]
    header[73] = finder[8] & 0xFE  # not initialized: the Finder places it
    struct.pack_into('>II', header, 83, len(data), len(resources))
    struct.pack_into('>II', header, 91, DATE_1997, DATE_1997)
    header[101] = finder[9]
    header[122] = header[123] = 129
    struct.pack_into('>H', header, 124, binascii.crc_hqx(bytes(header[:124]), 0))
    return b''.join(bytes(header) if part is None else
                    part + bytes(-len(part) % 128)
                    for part in (None, data, resources))


def convert_directory(source, output):
    os.makedirs(output, exist_ok=True)
    names = set()
    for entry in os.listdir(source):
        if os.path.isfile(os.path.join(source, entry)):
            names.add(entry[:-5] if entry.endswith('.rsrc') else entry)
    written = []
    for name in sorted(names):
        if '\r' in name:  # custom folder icon
            continue
        path = os.path.join(source, name)
        data = resources = finder = b''
        if os.path.exists(path):
            with open(path, 'rb') as f:
                data = f.read()
        if os.path.exists(path + '.rsrc'):
            with open(path + '.rsrc', 'rb') as f:
                resources, finder = read_appledouble(f.read())
        with open(os.path.join(output, name + '.bin'), 'wb') as f:
            f.write(pack(name, data, resources, finder))
        written.append(name)
    return written


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('source')
    ap.add_argument('output')
    args = ap.parse_args()
    convert_directory(args.source, args.output)


if __name__ == '__main__':
    main()
