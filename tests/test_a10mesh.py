import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), '..', 'tools'))
import a10db  # noqa: E402
import a10mesh  # noqa: E402

ONE = 0x40000000


def build_db(index_override=None):
    """One group, one triangular leaf, two footer colours."""
    syms = b'root\0tri\0mgColor\0'
    root, child, leaf = 0x14, 0x34, 0x58
    lod, verts, indices, face = 0x7C, 0x98, 0xB0, 0xB8
    footer, symoff = 0xCA, 0xD6
    buf = bytearray(symoff + len(syms))
    struct.pack_into('<IIHIHI', buf, 0, a10db.MAGIC, root, len(syms), symoff,
                     2, footer)
    struct.pack_into('<BBHHHIIIII', buf, root, 1, 0, 0, 1, 0, 1, child, 0, 0, 0)
    struct.pack_into('<9i', buf, child, ONE, 0, ONE, 0, ONE, 0, 0, 0, leaf)
    struct.pack_into('<BBHHH', buf, leaf, 2, 0, syms.index(b'tri\0'), 0, 0)
    struct.pack_into('<IIII', buf, leaf + 8, 0, 1000, 0, lod)
    struct.pack_into('<II', buf, leaf + 0x18, 0, 0)
    struct.pack_into('<BBHiihhIhhI', buf, lod, 3, 0, 0, 0, 1000, 3, 5, verts,
                     1, 1, face)
    struct.pack_into('<9h', buf, verts, 0, 0, 0, 32, 0, 0, 0, 32, 0)
    struct.pack_into('<3h', buf, verts + 18, 0, 0, 16384)
    third = 99 if index_override is not None else 2
    struct.pack_into('<4H', buf, indices, 0, 1, third, 0)
    struct.pack_into('<HHIHHHHH', buf, face, 0x80, 1, indices, 4, 0, 0, 0, 0)
    mg = syms.index(b'mgColor\0')
    struct.pack_into('<BBBBH', buf, footer, 0, 0, 0, 0, mg)
    struct.pack_into('<BBBBH', buf, footer + 6, 46, 57, 27, 0, mg)
    buf[symoff:] = syms
    return bytes(buf)


class A10MeshTest(unittest.TestCase):
    def test_triangle_and_colour(self):
        db = a10db.Database(build_db())
        leaf = a10mesh.find_leaf(db, 'tri')
        lod = a10mesh.lods(db, leaf)[0]
        self.assertEqual(lod.index, 0)
        self.assertEqual(lod.exponent, 5)
        self.assertEqual(lod.max_dist, 1000)
        self.assertEqual([lod.positioned(v) for v in lod.vertices],
                         [(0.0, 0.0, 0.0), (1.0, 0.0, 0.0), (0.0, 1.0, 0.0)])
        self.assertEqual(a10mesh.polygon(lod.faces[0]), [0, 1, 2])
        self.assertEqual(lod.faces[0].color, 1)
        palette = a10mesh.colors(db)
        self.assertEqual((palette[1].r, palette[1].g, palette[1].b), (46, 57, 27))
        self.assertEqual(palette[1].group, 'mgColor')

    def test_negative_exponent_restores_magnitude(self):
        lod = a10mesh.Lod(0, 0, 1, -3, [], [], [], 0)
        self.assertEqual(lod.positioned((4, -2, 1)), (32.0, -16.0, 8.0))

    def test_bad_index_is_rejected(self):
        db = a10db.Database(build_db(index_override=99))
        leaf = a10mesh.find_leaf(db, 'tri')
        with self.assertRaises(ValueError):
            a10mesh.lods(db, leaf)

    def test_obj_round_trip(self):
        db = a10db.Database(build_db())
        leaf = a10mesh.find_leaf(db, 'tri')
        lod = a10mesh.lods(db, leaf)[0]
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, 'tri.obj')
            self.assertEqual(a10mesh.write_obj(lod, a10mesh.colors(db), path, 'tri'),
                             (1, 0))
            with open(path, encoding='ascii') as obj_file:
                text = obj_file.read()
            with open(os.path.join(directory, 'tri.mtl'), encoding='ascii') as mtl_file:
                mtl = mtl_file.read()
        self.assertIn('v 0.000000 0.000000 0.000000', text)
        self.assertNotIn('\np ', '\n' + text)
        self.assertIn('v 1.000000 0.000000 0.000000', text)
        self.assertIn('f 1//1 2//1 3//1', text)
        self.assertIn('Kd 0.180392 0.223529 0.105882', mtl)

    def test_sprite_exports_points(self):
        face = a10mesh.Face(0xC1, 0, (0, 1, 2, 0), 0, 0, 0, 0)
        self.assertEqual(a10mesh.point_indices(face), [0, 1, 2])
        self.assertEqual(a10mesh.polygon(face), [])
        lod = a10mesh.Lod(
            0, 0, 100, 0,
            [(0, 0, 0), (100, 0, 0), (0, 100, 0)],
            [(0, 0, 0)],
            [face], 1)
        palette = [a10mesh.Color(255, 255, 255, 1, 'mgColor')]
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, 'stars.obj')
            self.assertEqual(
                a10mesh.write_obj(lod, palette, path, 'stars'), (0, 3))
            with open(path, encoding='ascii') as obj_file:
                text = obj_file.read()
        self.assertIn('p 1\np 2\np 3\n', text)
        self.assertNotIn('\nf ', '\n' + text)


if __name__ == '__main__':
    unittest.main()
