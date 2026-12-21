#!/usr/bin/env python3
"""Reader for A-10 Cuba! ``*.db`` mission/model/terrain databases.

Format notes live in docs/mission-format.md.  Usage:

    python3 -I tools/a10db.py FILE.db [--depth N] [--props] [--paths]
"""
import argparse
import bisect
import struct

MAGIC = 0x1A4F92ED
NODE_GROUP = 1
NODE_LEAF = 2
CHILD_SIZE = 0x24


class Node:
    def __init__(self, offset, kind, flags, name, count, aux, size, child_array,
                 prop_ptr):
        self.offset = offset
        self.kind = kind
        self.flags = flags
        self.name = name
        self.count = count
        self.aux = aux
        self.size = size
        self.child_array = child_array
        self.prop_ptr = prop_ptr
        self.children = []  # list of (transform, Node) for groups


class Database:
    def __init__(self, data):
        self.data = data
        magic, self.data_off, self.symsz, self.symoff, self.footer_count, \
            self.footer_off = struct.unpack_from('<IIHIHI', data, 0)
        if magic != MAGIC:
            raise ValueError('not an A-10 Cuba db (bad magic)')
        self.nodes = {}
        self.root = self._node(self.data_off)

    @classmethod
    def open(cls, path):
        with open(path, 'rb') as f:
            return cls(f.read())

    def u32(self, off):
        return struct.unpack_from('<I', self.data, off)[0]

    def symbol(self, sid):
        """Symbol string for a 16-bit symbol-table offset, or None."""
        if sid >= self.symsz:
            return None
        start = self.symoff + sid
        end = self.data.index(b'\0', start)
        return self.data[start:end].decode('latin1')

    def symbols(self):
        """Symbol id -> text, skipping empty entries."""
        return {off: text for off, text in self.symbol_entries()[0] if text}

    def symbol_entries(self):
        """Every NUL-terminated symbol, including empty ones, plus any
        unterminated tail inside the table. Offsets are byte offsets."""
        raw = self.data[self.symoff:self.symoff + self.symsz]
        entries, pos = [], 0
        while pos < len(raw):
            end = raw.find(b'\0', pos)
            if end < 0:
                return entries, raw[pos:]
            entries.append((pos, raw[pos:end].decode('latin1')))
            pos = end + 1
        return entries, b''

    def _node(self, off):
        if off in self.nodes:
            return self.nodes[off]
        d = self.data
        kind, flags, name, count, aux = struct.unpack_from('<BBHHH', d, off)
        size = self.u32(off + 8)
        child_array = self.u32(off + 12)
        prop_ptr = self.u32(off + 0x10) if kind == NODE_GROUP else 0
        node = Node(off, kind, flags, self.symbol(name), count, aux, size,
                    child_array, prop_ptr)
        self.nodes[off] = node
        if kind == NODE_GROUP:
            for i in range(count):
                ent = child_array + i * CHILD_SIZE
                words = struct.unpack_from('<8i', d, ent)
                child = self._node(self.u32(ent + 0x20))
                node.children.append((Transform(words), child))
        return node

    # -- property token streams ------------------------------------------
    def _boundaries(self):
        if not hasattr(self, '_bounds'):
            b = {self.symoff}
            for n in self.nodes.values():
                b.add(n.offset)
                if n.kind == NODE_GROUP:
                    b.add(n.child_array)
                    if n.prop_ptr:
                        b.add(n.prop_ptr)
                else:
                    for k in (0x14, 0x18, 0x1C, 0x20):
                        p = self.u32(n.offset + k)
                        if p:
                            b.add(p)
            self._bounds = sorted(b)
        return self._bounds

    def decode_tokens(self, start, end):
        """Decode a token stream: word = symbol | argcount << 16, then args.

        The unconsumed tail is discarded. ``decode_span`` keeps it.
        """
        tokens, _rest = self.decode_span(start, end)
        return tokens

    def decode_span(self, start, end, token_count=None):
        """Tokens in ``[start, end)``, and the raw words that did not decode.

        A token name is any symbol whose characters are letters, digits,
        ``_``, ``~``, or one of the punctuation tokens ``{``, ``}`` and ``|``.
        """
        words = [self.u32(o) for o in range(start, end - 3, 4)]
        out, i = [], 0
        while i < len(words) and (token_count is None or len(out) < token_count):
            w = words[i]
            name = self.symbol(w & 0xFFFF)
            nargs = w >> 16
            if not _token_name_ok(name) or i + nargs >= len(words):
                break
            args = [_signed(x) for x in words[i + 1:i + 1 + nargs]]
            out.append((name, args))
            i += 1 + nargs
        return out, [_signed(x) for x in words[i:]]

    def _node_tokens(self, node, start):
        if not start or not node.aux:
            return []
        bounds = self._boundaries()
        index = bisect.bisect_right(bounds, start)
        if index >= len(bounds):
            return []
        return self.decode_span(start, bounds[index], node.aux)[0]

    def properties(self, node):
        """Property tokens of a group node (empty list if none)."""
        return self._node_tokens(node, node.prop_ptr)

    def path_script(self, node):
        """Leaf script at +0x20, with the token count at +6."""
        if node.kind != NODE_LEAF:
            return []
        return self._node_tokens(node, self.u32(node.offset + 0x20))


def _signed(word):
    return word - (1 << 32) if word >= 1 << 31 else word


def _token_name_ok(name):
    if not name:
        return False
    for ch in name:
        if not (ch.isalnum() or ch in '_~{}|'):
            return False
    return True


class Transform:
    """Child placement: flags, three Q14 basis vectors and a position."""

    def __init__(self, words):
        self.words = words
        # Keep the five packed words for the version 1 text dump.
        fields = struct.unpack('<H9h', struct.pack('<5i', *words[:5]))
        self.flags = fields[0]
        self.basis = tuple(tuple(v / 16384 for v in fields[i:i + 3])
                           for i in (1, 4, 7))
        self.cos, _, self.sin = self.basis[0]
        self.pos = tuple(words[5:8])

    @property
    def heading_deg(self):
        import math
        return math.degrees(math.atan2(self.sin, self.cos))


def dump(db, node, depth, props, paths, indent=0, seen=None):
    seen = set() if seen is None else seen
    pad = '  ' * indent
    kind = 'G' if node.kind == NODE_GROUP else 'L'
    print('%s%s %s @%#x' % (pad, kind, node.name, node.offset))
    if props:
        for name, args in db.properties(node):
            print('%s    . %s%s' % (pad, name, args if args else ''))
    if paths and node.kind == NODE_LEAF:
        for name, args in db.path_script(node):
            print('%s    ~ %s%s' % (pad, name, args if args else ''))
    if node.offset in seen or indent >= depth:
        return
    seen.add(node.offset)
    for tr, child in node.children:
        print('%s  pos=%s hdg=%.1f' % (pad, tr.pos, tr.heading_deg))
        dump(db, child, depth, props, paths, indent + 1, seen)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('db')
    ap.add_argument('--depth', type=int, default=3)
    ap.add_argument('--props', action='store_true')
    ap.add_argument('--paths', action='store_true')
    a = ap.parse_args()
    db = Database.open(a.db)
    dump(db, db.root, a.depth, a.props, a.paths)


if __name__ == '__main__':
    main()
