import os
import struct
import subprocess
import sys
import tempfile
import unittest

TOOLS = os.path.join(os.path.dirname(__file__), '..', 'tools')
sys.path.insert(0, TOOLS)
import a10db  # noqa: E402
import a10mac  # noqa: E402
import a10mesh  # noqa: E402


def build_mac_db():
    """Synthetic database: root group with properties -> one triangle leaf.

    The mesh sits before the properties so that growing its faces has to
    move the pointers behind it.
    """
    names = (b'root', b'craft', b'pilot', b'time', b'grey')
    syms = b''.join(n + b'\0' for n in names)
    sid = {n: syms.index(n + b'\0') for n in names}
    out = bytearray(0x14)

    def put(fmt, *values):
        off = len(out)
        out.extend(struct.pack('>' + fmt, *values))
        return off

    root = put('32x')
    lod = put('28x')
    vertices = put('6h', 1, 2, 3, -4, -5, -6)
    more = put('9h', 7, 8, 9, 0, 0, 16384, 0, 0, 16384)
    assert more == vertices + 12
    faces = put('HHHIBBBB', 1, 0, 4, 0, 2, 0, 0, 0xB1)
    put('HHHIBBBB', 1, 0, 4, 0, 0, 0, 0, 7)
    first = put('4H', 0, 1, 2, 0)
    second = put('4H', 2, 1, 0, 2)
    struct.pack_into('>I', out, faces + 6, first)
    struct.pack_into('>I', out, faces + a10mac.FACE_SIZE + 6, second)
    leaf = put('BBHHIIIIIIHI', 2, 0, sid[b'craft'], 0, 5, 3000, 9, lod, 0, 0,
               1, 0)
    script = put('HHi', sid[b'time'], 1, -7)
    struct.pack_into('>I', out, leaf + 0x20, script)
    props = put('HHHHiii', sid[b'pilot'], 0, sid[b'time'], 3, 0, 1, 30)
    array = put('H9h3iI', 7, 16384, 0, 0, 0, 16384, 0, 0, 0, 16384,
                100, -200, 300, leaf)
    struct.pack_into('>BBHHIIHIIII', out, root, 1, 0, sid[b'root'], 1, 1,
                     array, 2, props, 0, 0, 211200)
    struct.pack_into('>BBHiihIhhhI', out, lod, 3, 0, sid[b'craft'], 0, 3000,
                     3, vertices, 1, 1, 2, faces)
    colors = put('BBBBH', 46, 57, 27, 1, sid[b'grey'])
    symbols = put('%ds' % len(syms), syms)
    struct.pack_into('>IIHIHI', out, 0, a10mac.DB_MAGIC, root, len(syms),
                     symbols, 1, colors)
    return bytes(out)


def build_container(entries, name=b'theater', needs=b'macsim1.3\0'):
    data = struct.pack('>IHH32s4xI', a10mac.CONTAINER_MAGIC, 1, 0, name,
                       len(needs)) + needs
    for kind, entry_name, payload in entries:
        data += struct.pack('>II32s4x', kind, len(payload) + 0x2C,
                            entry_name) + payload
    return data


def build_missions(prefix, numbers):
    """Mac database: scenarios -> WORLD -> missions in the given order.

    Every mission holds a C-5, then a group with an A-10 that has a pilot
    and one that waits on a path.
    """
    names = [b'scenarios', b'WORLD', b'units', b'chit', b'c5', b'a10',
             b'pilot', b'path'] + [prefix + b'%d' % n for n in numbers]
    syms = b''.join(n + b'\0' for n in names)
    out = bytearray(0x14)

    def sid(name):
        return (b'\0' + syms).index(b'\0' + name + b'\0')

    def group(name, children=(), words=()):
        array = len(out)
        for child in children:
            out.extend(struct.pack('>H9h3iI', 0, 16384, 0, 0, 0, 16384, 0, 0,
                                   0, 16384, 0, 0, 0, child))
        props = len(out)
        for word in words:
            out.extend(struct.pack('>HH', sid(word), 0))
        node = len(out)
        out.extend(struct.pack('>BBHHIIHIIII', 1, 0, sid(name), len(children),
                               0, array, len(words), props, 0, 0, 0))
        return node

    missions = [
        group(prefix + b'%d' % n, (
            group(b'c5', words=(b'chit', b'c5')),
            group(b'units', (
                group(b'pilot', words=(b'chit', b'a10', b'pilot', b'path')),
                group(b'path', words=(b'chit', b'a10', b'path'))))))
        for n in numbers]
    root = group(b'scenarios', (group(b'WORLD', missions),))
    struct.pack_into('>IIHIHI', out, 0, a10mac.DB_MAGIC, root, len(syms),
                     len(out), 0, len(out) + len(syms))
    return bytes(out) + syms


def build_theater(prefix, numbers):
    return build_container([
        (a10mac.DB_MAGIC, b'theater.MACdb', build_missions(prefix, numbers)),
        (a10mac.DB_MAGIC, b'terrainx.MACdb', build_mac_db())],
        {b'germny': b'germany', b'redflg': b'redflag'}.get(prefix, prefix))


class ContainerTest(unittest.TestCase):
    def test_entries(self):
        data = build_container([(a10mac.CODE_TYPE, b'one.MACo', b'code'),
                                (a10mac.DB_MAGIC, b'two.MACdb', b'')])
        name, needs, entries = a10mac.read_container(data)
        self.assertEqual((name, needs), ('theater', 'macsim1.3'))
        self.assertEqual([(e.kind, e.name, e.data) for e in entries],
                         [(a10mac.CODE_TYPE, 'one.MACo', b'code'),
                          (a10mac.DB_MAGIC, 'two.MACdb', b'')])

    def test_no_required_module(self):
        data = build_container([], needs=b'')
        self.assertEqual(a10mac.read_container(data), ('theater', '', []))

    def test_rejects_bad_input(self):
        good = build_container([(a10mac.DB_MAGIC, b'x', b'payload')])
        for bad in (b'', b'\0' * 64, good[:-1], good[:0x3C]):
            with self.assertRaises(ValueError):
                a10mac.read_container(bad)


class ConvertTest(unittest.TestCase):
    def setUp(self):
        self.source = build_mac_db()
        self.data, self.unknown = a10mac.convert_database(self.source)
        self.db = a10db.Database(self.data)

    def test_every_byte_is_known(self):
        self.assertEqual(self.unknown, 0)
        self.assertEqual(len(self.data), len(self.source) + 2 * 4)

    def test_scene_graph(self):
        root = self.db.root
        self.assertEqual((root.name, root.size), ('root', 1))
        self.assertEqual(self.db.properties(root),
                         [('pilot', []), ('time', [0, 1, 30])])
        placement, leaf = root.children[0]
        self.assertEqual(placement.pos, (100, -200, 300))
        self.assertEqual(placement.basis, ((1, 0, 0), (0, 1, 0), (0, 0, 1)))
        self.assertEqual(leaf.name, 'craft')
        self.assertEqual(self.db.path_script(leaf), [('time', [-7])])

    def test_mesh(self):
        _, leaf = self.db.root.children[0]
        lod = self.db.u32(leaf.offset + a10mesh.LOD_OFFSETS[0])
        near, far, count, exponent, vptr, roots, faces, fptr = \
            struct.unpack_from('<iihhIhhI', self.data, lod + 4)
        self.assertEqual((near, far, count, exponent, roots, faces),
                         (0, 3000, 3, 1, 1, 2))
        self.assertEqual(struct.unpack_from('<9h', self.data, vptr),
                         (1, 2, 3, -4, -5, -6, 7, 8, 9))
        first = struct.unpack_from('<HHIHHHHH', self.data, fptr)
        second = struct.unpack_from('<HHIHHHHH', self.data, fptr + 0x12)
        self.assertEqual(first[3:], (4, 2, 0, 0, 0xB1))
        self.assertEqual(struct.unpack_from('<4H', self.data, first[2]),
                         (0, 1, 2, 0))
        self.assertEqual(struct.unpack_from('<4H', self.data, second[2]),
                         (2, 1, 0, 2))

    def test_truncated_database(self):
        with self.assertRaises(ValueError):
            a10mac.convert_database(self.source[:-20])


class AdaptTest(unittest.TestCase):
    def names(self, node):
        return [child.name for _, child in node.children]

    def test_missions_and_player(self):
        data, unknown = a10mac.convert_database(
            build_missions(b'germny', (0, 2, 1)))
        self.assertEqual(unknown, 0)
        adapted = a10mac.adapt_missions(data)
        self.assertEqual(len(adapted), len(data))
        world = a10db.Database(adapted).root.children[0][1]
        self.assertEqual(self.names(world), ['germny0', 'germny2', 'germny1'])
        self.assertEqual(a10mac.mission_names(data), self.names(world))
        for _, mission in world.children:
            self.assertEqual(self.names(mission), ['units', 'c5'])
            self.assertEqual(self.names(mission.children[0][1]),
                             ['path', 'pilot'])

    def test_other_databases_stay(self):
        for source in (build_mac_db(), build_missions(b'miss', (1, 0))):
            data, _ = a10mac.convert_database(source)
            self.assertEqual(a10mac.adapt_missions(data), data)


class CommandTest(unittest.TestCase):
    def test_writes_database_inside_the_directory(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = os.path.join(tmp, 'Theater')
            with open(source, 'wb') as f:
                f.write(build_container(
                    [(a10mac.DB_MAGIC, b'../x.MACdb', build_mac_db()),
                     (a10mac.CODE_TYPE, b'x0.MACo', b'code')]))
            out = os.path.join(tmp, 'out')
            subprocess.run([sys.executable, '-I',
                            os.path.join(TOOLS, 'a10mac.py'), source, '-o',
                            out], check=True, capture_output=True)
            self.assertEqual(os.listdir(out), ['x.db'])
            result = subprocess.run(
                [sys.executable, '-I', os.path.join(TOOLS, 'a10mac.py'),
                 source, '--cuba', '-o', out], capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn('not a theater', result.stderr)
            with open(source, 'wb') as f:
                f.write(build_theater(b'qs', (0, 1)))
            subprocess.run([sys.executable, '-I',
                            os.path.join(TOOLS, 'a10mac.py'), source, '--cuba',
                            '-o', out], check=True, capture_output=True)
            self.assertEqual(sorted(os.listdir(out)),
                             ['CubaModels.db', 'CubaTerrain.db', 'x.db'])
            self.assertEqual(
                a10db.Database.open(os.path.join(out, 'x.db')).root.name,
                'root')


if __name__ == '__main__':
    unittest.main()
