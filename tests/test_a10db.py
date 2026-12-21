import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'tools'))
import a10db  # noqa: E402

ONE = 0x40000000


def build_db():
    """Tiny synthetic db: root group -> one leaf-less child group with props."""
    syms = b'root\0unit\0pilot\0time\0'
    off = {n: syms.index(n.encode() + b'\0') for n in ('root', 'unit', 'pilot', 'time')}
    base = 0x14
    root = base
    root_arr = root + 0x20
    unit = root_arr + 0x24
    unit_arr = unit + 0x20
    props = unit_arr + 0x24
    prop_words = [off['pilot'], off['time'] | 3 << 16, 0, 1, 30]
    props_end = props + 4 * len(prop_words)
    symoff = props_end
    buf = bytearray(symoff + len(syms))
    struct.pack_into('<IIHIHI', buf, 0, a10db.MAGIC, 0x14, len(syms), symoff, 0, 0)
    struct.pack_into('<BBHHHI I', buf, root, 1, 0, off['root'], 1, 0, 2, root_arr)
    struct.pack_into('<9i', buf, root_arr, ONE, 0, ONE, 0, ONE, 100, 200, 300, unit)
    struct.pack_into('<BBHHHI I I', buf, unit, 1, 0, off['unit'], 0, 2, 0,
                     unit_arr, props)
    struct.pack_into('<%dI' % len(prop_words), buf, props, *prop_words)
    buf[symoff:] = syms
    return bytes(buf)


class A10DbTest(unittest.TestCase):
    def setUp(self):
        self.db = a10db.Database(build_db())

    def test_bad_magic(self):
        with self.assertRaises(ValueError):
            a10db.Database(b'\0' * 32)

    def test_tree_and_transform(self):
        root = self.db.root
        self.assertEqual(root.name, 'root')
        tr, unit = root.children[0]
        self.assertEqual(unit.name, 'unit')
        self.assertEqual(tr.pos, (100, 200, 300))
        self.assertAlmostEqual(tr.heading_deg, 0.0)

    def test_tilted_placement(self):
        buf = bytearray(build_db())
        struct.pack_into('<H9h', buf, 0x34, 7, 0, 0, -16384, 16384, 0, 0, 0, -16384, 0)
        tr, _ = a10db.Database(buf).root.children[0]
        self.assertEqual(tr.flags, 7)
        self.assertEqual(tr.basis, ((0, 0, -1), (1, 0, 0), (0, -1, 0)))
        self.assertEqual(tr.heading_deg, -90)
        self.assertEqual(tr.pos, (100, 200, 300))

    def test_token_count_limits_valid_looking_tail(self):
        buf = bytearray(build_db())
        struct.pack_into('<H', buf, 0x58 + 6, 1)
        db = a10db.Database(buf)
        _, unit = db.root.children[0]
        self.assertEqual(db.properties(unit), [('pilot', [])])

    def test_properties(self):
        _, unit = self.db.root.children[0]
        self.assertEqual(self.db.properties(unit),
                         [('pilot', []), ('time', [0, 1, 30])])

    def test_symbols(self):
        self.assertEqual(self.db.symbols()[0], 'root')


def build_leaf_db():
    """Leaf whose token stream is followed by a coarser LOD, then LOD 0.

    The LOD header begins with a word that is itself a legal token, so a
    reader that runs until LOD 0 swallows it.
    """
    names = ('root', 'craft', 'sta', 'bogus')
    syms = b''.join(n.encode() + b'\0' for n in names)
    off = {}
    pos = 0
    for name in names:
        off[name] = pos
        pos += len(name) + 1
    root = 0x14
    root_arr = root + 0x20
    leaf = root_arr + 0x24
    script = leaf + 0x24
    words = [off['craft'], off['sta'] | 3 << 16, 1, 2, 3]
    lod2 = script + 4 * len(words)
    lod0 = lod2 + 4
    symoff = lod0 + 4
    buf = bytearray(symoff + len(syms))
    struct.pack_into('<IIHIHI', buf, 0, a10db.MAGIC, root, len(syms), symoff, 0, 0)
    struct.pack_into('<BBHHHII', buf, root, 1, 0, off['root'], 1, 0, 1, root_arr)
    struct.pack_into('<9i', buf, root_arr, ONE, 0, ONE, 0, ONE, 0, 0, 0, leaf)
    struct.pack_into('<BBHHH', buf, leaf, 2, 0, off['craft'], 0, 2)
    struct.pack_into('<IIII', buf, leaf + 0x14, lod0, 0, lod2, script)
    struct.pack_into('<%dI' % len(words), buf, script, *words)
    struct.pack_into('<I', buf, lod2, off['bogus'])
    buf[symoff:] = syms
    return bytes(buf)


class A10LeafScriptTest(unittest.TestCase):
    def test_script_stops_before_the_coarser_lod(self):
        db = a10db.Database(build_leaf_db())
        _, leaf = db.root.children[0]
        self.assertEqual(leaf.kind, a10db.NODE_LEAF)
        self.assertEqual(db.path_script(leaf),
                         [('craft', []), ('sta', [1, 2, 3])])


def build_brace_db():
    """Leaf script that uses the punctuation tokens and a '~' name."""
    names = ('', 'root', 'egg', '{', 'a10lw~', '|', '}')
    parts = [n.encode('latin1') + b'\0' for n in names]
    syms = b''.join(parts)
    off = {}
    pos = 0
    for name, part in zip(names, parts):
        off[name] = pos
        pos += len(part)
    root = 0x14
    root_arr = root + 0x20
    leaf = root_arr + 0x24
    script = leaf + 0x24
    words = [off['{'], off['a10lw~'], off['|'], off['}']]
    end = script + 4 * len(words)
    symoff = end
    buf = bytearray(symoff + len(syms))
    struct.pack_into('<IIHIHI', buf, 0, a10db.MAGIC, root, len(syms), symoff, 0, 0)
    struct.pack_into('<BBHHHII', buf, root, 1, 0, off['root'], 1, 0, 1, root_arr)
    struct.pack_into('<9i', buf, root_arr, ONE, 0, ONE, 0, ONE, 0, 0, 0, leaf)
    struct.pack_into('<BBHHH', buf, leaf, 2, 0, off['egg'], 0, 4)
    struct.pack_into('<I', buf, leaf + 0x20, script)
    struct.pack_into('<%dI' % len(words), buf, script, *words)
    buf[symoff:] = syms
    return bytes(buf)


class A10SymbolTest(unittest.TestCase):
    def test_empty_symbol_is_kept_and_braces_decode(self):
        db = a10db.Database(build_brace_db())
        entries, tail = db.symbol_entries()
        self.assertEqual(entries[0], (0, ''))
        self.assertEqual(tail, b'')
        self.assertNotIn(0, db.symbols())
        _, leaf = db.root.children[0]
        self.assertEqual(db.path_script(leaf),
                         [('{', []), ('a10lw~', []), ('|', []), ('}', [])])


if __name__ == '__main__':
    unittest.main()
