#!/usr/bin/env python3
"""Unpack Mac A-10 Attack! theaters into A-10 Cuba! style databases.

A Mac theater (``Training``, ``Germany``, ``Quickstart``) and the simulator
(``macsim1.x``) are containers of named entries. A database entry holds the
same scene graph as a Cuba ``*.db``, in big-endian order with some fields
reordered and narrower mesh faces. Format notes live in docs/mac-attack.md.  Usage:

    python3 -I tools/a10mac.py FILE [--list] [-o DIRECTORY]
"""
import argparse
import bisect
import os
import struct
import sys

CONTAINER_MAGIC = 0x98AD3FF2
DB_MAGIC = 0x1A4F92ED
CODE_TYPE = 0x107
ENTRY_HEADER = 0x2C
NODE_GROUP = 1
NODE_LEAF = 2
FACE_SIZE = 14


class Entry:
    def __init__(self, kind, name, data):
        self.kind = kind
        self.name = name
        self.data = data


def _text(raw):
    return raw.split(b'\0', 1)[0].decode('mac_roman')


def read_container(data):
    """Return (container name, name of the required module, entries)."""
    if len(data) < 0x30 or struct.unpack_from('>I', data)[0] != CONTAINER_MAGIC:
        raise ValueError('not an A-10 Attack! container (bad magic)')
    name = _text(data[8:0x28])
    need_size = struct.unpack_from('>I', data, 0x2C)[0]
    pos = 0x30 + need_size
    if pos > len(data):
        raise ValueError('truncated container header')
    needs = _text(data[0x30:pos])
    entries = []
    while pos < len(data):
        if pos + ENTRY_HEADER > len(data):
            raise ValueError('truncated entry header at %#x' % pos)
        kind, size = struct.unpack_from('>II', data, pos)
        if size < ENTRY_HEADER or pos + size > len(data):
            raise ValueError('bad entry size at %#x' % pos)
        entries.append(Entry(kind, _text(data[pos + 8:pos + 0x28]),
                             data[pos + ENTRY_HEADER:pos + size]))
        pos += size
    return name, needs, entries


class _Record:
    """A decoded source range and the Cuba layout that replaces it."""

    def __init__(self, size, fmt, values, pointers=()):
        self.size = size
        self.fmt = '<' + fmt
        self.values = values
        self.pointers = pointers  # indexes of file offsets in ``values``
        self.new_size = struct.calcsize(self.fmt)


class _Converter:
    """Collect every record, then write them back in the same order.

    Mesh faces grow from 14 to 18 bytes, so later offsets move.
    """

    def __init__(self, data):
        self.src = data
        self.records = {}

    def read(self, off, fmt):
        if off < 0 or off + struct.calcsize('>' + fmt) > len(self.src):
            raise ValueError('record at %#x runs past the end' % off)
        return struct.unpack_from('>' + fmt, self.src, off)

    def add(self, off, size, fmt, values, pointers=()):
        if size:
            self.records[off] = _Record(size, fmt, values, pointers)

    def same(self, off, fmt, pointers=()):
        """Record whose fields only change byte order."""
        values = self.read(off, fmt)
        self.add(off, struct.calcsize('>' + fmt), fmt, values, pointers)
        return values

    def tokens(self, off, count):
        start, fmt, values = off, '', []
        for _ in range(count):
            symbol, args = self.read(off, 'HH')
            values += (symbol, args)
            values += self.read(off + 4, '%dI' % args)
            fmt += 'HH%dI' % args
            off += 4 + 4 * args
        self.add(start, off - start, fmt, values)

    def lod(self, off):
        (kind, flags, name, near, far, vertices, vptr, exponent, roots,
         faces, fptr) = self.read(off, 'BBHiihIhhhI')
        if vertices < 0 or faces < 0:
            raise ValueError('negative count in LOD at %#x' % off)
        self.add(off, 0x1C, 'BBHiihhIhhI',
                 (kind, flags, name, near, far, vertices, exponent, vptr,
                  roots, faces, fptr), (7, 10))
        self.same(vptr, '%dh' % (3 * (vertices + faces)))
        for i in range(faces):
            at = fptr + i * FACE_SIZE
            (flags, color, count, indices, left, right, following,
             material) = self.read(at, 'HHHIBBBB')
            self.add(at, FACE_SIZE, 'HHIHHHHH',
                     (flags, color, indices, count, left, right, following,
                      material), (2,))
            self.same(indices, '%dH' % count)

    def node(self, off):
        """Collect one node and return the offsets of its children."""
        kind = self.read(off, 'B')[0]
        if kind == NODE_GROUP:
            (_, flags, name, count, below, array, tokens, props, w14, w18,
             bound) = self.read(off, 'BBHHIIHIIII')
            self.add(off, 0x20, 'BBHHHIIIIII',
                     (kind, flags, name, count, tokens, below, array, props,
                      w14, w18, bound), (6, 7))
            self.tokens(props, tokens)
            return [self.same(array + i * 0x24, 'H9h3iI', (13,))[-1]
                    for i in range(count)]
        if kind == NODE_LEAF:
            (_, flags, name, count, w8, far, bound, lod0, lod1, lod2,
             tokens, script) = self.read(off, 'BBHHIIIIIIHI')
            self.add(off, 0x24, 'BBHHHIIIIIII',
                     (kind, flags, name, count, tokens, w8, far, bound, lod0,
                      lod1, lod2, script), (8, 9, 10, 11))
            self.tokens(script, tokens)
            for ptr in (lod0, lod1, lod2):
                if ptr:
                    self.lod(ptr)
            return []
        raise ValueError('unknown node type %d at %#x' % (kind, off))

    def layout(self):
        """Write the records out and count the bytes none of them covers."""
        starts = sorted(self.records)
        growth, pos, moved = [], 0, 0
        for off in starts:
            if off < pos:
                raise ValueError('overlapping records at %#x' % off)
            record = self.records[off]
            growth.append(moved)
            moved += record.new_size - record.size
            pos = off + record.size
        ends = growth[1:] + [moved]

        def relocate(ptr):
            index = bisect.bisect_right(starts, ptr) - 1
            if not ptr or index < 0:
                return ptr
            return ptr + (growth if starts[index] == ptr else ends)[index]

        out, pos, unknown = bytearray(), 0, 0
        for off in starts:
            record = self.records[off]
            out += self.src[pos:off]
            unknown += off - pos
            values = list(record.values)
            for index in record.pointers:
                values[index] = relocate(values[index])
            out += struct.pack(record.fmt, *values)
            pos = off + record.size
        out += self.src[pos:]
        return bytes(out), unknown + len(self.src) - pos

    def run(self):
        magic, root, sym_size, sym_off, colors, color_off = \
            self.same(0, 'IIHIHI', (1, 3, 5))
        if magic != DB_MAGIC:
            raise ValueError('not an A-10 Attack! database (bad magic)')
        self.same(sym_off, '%ds' % sym_size)
        for i in range(colors):
            self.same(color_off + i * 6, 'BBBBH')
        seen, pending = set(), [root]
        while pending:
            off = pending.pop()
            if off not in seen:
                seen.add(off)
                pending.extend(self.node(off))
        return self.layout()


def convert_database(data):
    """Return (little-endian Cuba layout, number of bytes not understood)."""
    return _Converter(data).run()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('file')
    ap.add_argument('--list', action='store_true',
                    help='list the entries and write nothing')
    ap.add_argument('-o', '--output', metavar='DIRECTORY', default='.')
    args = ap.parse_args()
    with open(args.file, 'rb') as f:
        try:
            name, needs, entries = read_container(f.read())
        except ValueError as err:
            sys.exit('%s: %s' % (args.file, err))
    print('%s%s: %d entries' % (name, ' (needs %s)' % needs if needs else '',
                                len(entries)))
    if args.list:
        for entry in entries:
            print('%#010x %8d %s' % (entry.kind, len(entry.data), entry.name))
        return
    os.makedirs(args.output, exist_ok=True)
    for entry in entries:
        if entry.kind != DB_MAGIC:
            continue
        converted, unknown = convert_database(entry.data)
        # The name comes from the file: keep it inside the output directory.
        base = os.path.basename(entry.name.replace('.MACdb', '')) or 'unnamed'
        path = os.path.join(args.output, base + '.db')
        with open(path, 'wb') as f:
            f.write(converted)
        print('%s: %d bytes, %d not understood' % (path, len(converted),
                                                    unknown))


if __name__ == '__main__':
    main()
