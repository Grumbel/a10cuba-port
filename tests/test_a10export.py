import os
import struct
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'tools'))
import a10db  # noqa: E402
import a10export  # noqa: E402

ONE = 0x40000000


def build_db():
    """Groups, a shared child, a brace script, one triangle, a 4-byte gap."""
    names = ['', 'root', 'unit', 'pilot', 'time', 'craft', 'sta', 'a10lw~',
             '{', '}', 'mgColor']
    syms = b''.join(name.encode('latin1') + b'\0' for name in names)
    off = {}
    pos = 0
    for name in names:
        off[name] = pos
        pos += len(name) + 1
    root, root_arr = 0x14, 0x34
    unit, unit_arr, props = 0x7c, 0x9c, 0xc0
    prop_words = [off['pilot'], off['time'] | 3 << 16, 0, 1, 30]
    leaf = props + 4 * len(prop_words)
    script = leaf + 0x24
    script_words = [off['{'], off['a10lw~'], off['sta'] | 2 << 16, 1, 2,
                    off['}']]
    lod = script + 4 * len(script_words)
    verts = lod + 0x1c
    indices = verts + 24
    face = indices + 8
    gap = face + 0x12
    footer = gap + 4
    symoff = footer + 6
    buf = bytearray(symoff + len(syms))
    struct.pack_into('<IIHIHI', buf, 0, a10db.MAGIC, root, len(syms), symoff,
                     1, footer)
    struct.pack_into('<BBHHHIIIIII', buf, root, 1, 0, off['root'], 2, 0,
                     3, root_arr, 0, 0, 0, 211200)
    struct.pack_into('<9i', buf, root_arr, ONE, 0, ONE, 0, ONE, 100, 200, 300,
                     unit)
    struct.pack_into('<9i', buf, root_arr + 0x24, ONE, 0, ONE, 0, ONE, 5, 6, 7,
                     unit)
    struct.pack_into('<BBHHHIIIIII', buf, unit, 1, 0, off['unit'], 1, 0,
                     1, unit_arr, props, 0, 0, 0)
    struct.pack_into('<9i', buf, unit_arr, ONE, 0, ONE, 0, ONE, 0, 0, 0, leaf)
    struct.pack_into('<%dI' % len(prop_words), buf, props, *prop_words)
    struct.pack_into('<BBHHH', buf, leaf, 2, 0, off['craft'], 33, 4)
    struct.pack_into('<IIIIIII', buf, leaf + 8, 7, 1000, 9, lod, 0, 0, script)
    struct.pack_into('<%dI' % len(script_words), buf, script, *script_words)
    struct.pack_into('<BBHiihhIhhI', buf, lod, 3, 0, 0x1409, 0, 1000, 3, 5,
                     verts, 1, 1, face)
    struct.pack_into('<9h', buf, verts, 0, 0, 0, 32, 0, 0, 0, 32, 0)
    struct.pack_into('<3h', buf, verts + 18, 0, 0, 16384)
    struct.pack_into('<4H', buf, indices, 0, 1, 2, 0)
    struct.pack_into('<HHIHHHHH', buf, face, 0x0001, 0, indices, 4, 0, 0, 0,
                     0x00b0)
    buf[gap:gap + 4] = b'\xab\xab\xab\xab'
    struct.pack_into('<BBBBH', buf, footer, 10, 20, 30, 1, off['mgColor'])
    buf[symoff:] = syms
    return bytes(buf)


class A10ExportTest(unittest.TestCase):
    def setUp(self):
        self.db = a10db.Database(build_db())
        self.text = a10export.export_text(self.db)

    def test_unclaimed_bytes_are_only_the_gap(self):
        self.assertEqual(a10export.unclaimed(self.db), [(0x15e, 4)])

    def test_dump_keeps_every_structure(self):
        text = self.text
        self.assertTrue(text.startswith('# A-10 Cuba! database text dump'))
        self.assertIn('\na10db-text 1\n', text)
        self.assertIn('symbol 0x0 ""\n', text)
        self.assertIn('color 0 10 20 30 1 mgColor\n', text)
        self.assertEqual(text.count('\nnode '), 3)
        self.assertEqual(text.count(' group unit\n'), 1)
        self.assertEqual(text.count('\n  child\n'), 3)
        self.assertIn('pos 100 200 300\n', text)
        self.assertIn('pos 5 6 7\n', text)
        self.assertIn('heading 0.000\n', text)
        self.assertIn('word 0x1c 211200\n', text)
        self.assertIn('    pilot\n', text)
        self.assertIn('    time 0 1 30\n', text)
        self.assertIn('  count 33\n', text)
        self.assertIn('  aux 4\n', text)
        self.assertIn('    "{"\n', text)
        self.assertIn('    a10lw~\n', text)
        self.assertIn('    sta 1 2\n', text)
        self.assertIn('    "}"\n', text)
        self.assertIn('    u16 0x02 0x1409\n', text)
        self.assertIn('    v 0 0 0\n    v 32 0 0\n    v 0 32 0\n', text)
        self.assertIn('    n 0 0 16384\n', text)
        self.assertIn('    f 0x0001 0 0x00b0 0 0 0 0 1 2 0\n', text)
        self.assertIn('gap 0x15e 4\n  ab ab ab ab\n', text)
        # The shared group is defined once and referred to from both parents.
        self.assertEqual(text.count('\n    ref '), 3)


if __name__ == '__main__':
    unittest.main()
