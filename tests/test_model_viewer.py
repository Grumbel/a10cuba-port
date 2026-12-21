#!/usr/bin/env python3
"""Draw a synthetic quad and check the snapshot.

The default path uses OpenGL ES 2 or OpenGL 3.3 and falls back to the CPU
rasterizer when no context is available. ``--software`` forces the CPU path.
"""
import os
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


def build_quad_db(marking=False):
    """Two leaves. ``red`` has an unlit red LOD 0 and a green LOD 1."""
    magic = 0x1A4F92ED
    one = 0x40000000
    syms = b'root\0red\0green\0'
    buf = bytearray(0xBC)
    payloads = bytearray()

    def add(blob):
        off = 0xBC + len(payloads)
        payloads.extend(blob)
        return off

    def add_lod(color):
        hdr = add(bytes(0x1C))
        faces = 2 if marking and color == 0 else 1
        verts = add(struct.pack('<12h', -1, -1, 0, 1, -1, 0, 1, 1, 0, -1, 1, 0) +
                    bytes(6 * faces))
        indices = add(struct.pack('<4H', 0, 1, 2, 3))
        if faces == 2:
            face = add(struct.pack('<HHIHHHHH', 0x81, color, indices, 4, 0, 0, 1, 0))
            add(struct.pack('<HHIHHHHH', 0x80, 1, indices, 4, 0, 0, 0, 0))
        else:
            face = add(struct.pack('<HHIHHHHH', 0x80, color, indices, 4, 0, 0, 0, 0))
        struct.pack_into('<BBHiihhIhhI', payloads, hdr - 0xBC, 3, 0, 0, 0, 1000,
                         4, 0, verts, 1, faces, face)
        return hdr

    red0 = add_lod(0)
    red1 = add_lod(1)
    green0 = add_lod(2)
    struct.pack_into('<IIHIHI', buf, 0, magic, 0x14, len(syms), 0, 2, 0)
    struct.pack_into('<BBHHHIIIII', buf, 0x14, 1, 0, 0, 2, 0, 2, 0x34, 0, 0, 0)
    struct.pack_into('<9i', buf, 0x34, one, 0, one, 0, one, 0, 0, 0, 0x7C)
    struct.pack_into('<9i', buf, 0x58, one, 0, one, 0, one, 0, 0, 0, 0x9C)
    struct.pack_into('<BBHHH', buf, 0x7C, 2, 0, syms.index(b'red\0'), 0, 0)
    struct.pack_into('<III', buf, 0x7C + 0x14, red0, red1, 0)
    struct.pack_into('<BBHHH', buf, 0x9C, 2, 0, syms.index(b'green\0'), 0, 0)
    struct.pack_into('<III', buf, 0x9C + 0x14, green0, 0, 0)
    footer = add(struct.pack('<BBBBH', 255, 0, 0, 0, 0))
    add(struct.pack('<BBBBH', 0, 255, 0, 0, 0))
    add(struct.pack('<BBBBH', 0, 0, 255, 0, 0))
    symoff = add(syms)
    struct.pack_into('<IIHIHI', buf, 0, magic, 0x14, len(syms), symoff, 3, footer)
    return bytes(buf) + bytes(payloads)


def build_point_db(flags=0xC1, span=100):
    """``stars`` is three points. ``gone`` is one hidden triangle."""
    magic = 0x1A4F92ED
    one = 0x40000000
    syms = b'root\0stars\0gone\0'
    base = 0xBC
    buf = bytearray(base)
    payloads = bytearray()

    def add(blob):
        off = base + len(payloads)
        payloads.extend(blob)
        return off

    def add_lod(flags, color, coords, indices):
        hdr = add(bytes(0x1C))
        nvert = len(coords) // 3
        # A zero normal leaves the stored colour unlit, as the quad fixture does.
        vptr = add(struct.pack('<' + 'h' * len(coords), *coords) +
                   struct.pack('<3h', 0, 0, 0))
        ip = add(struct.pack('<' + 'H' * len(indices), *indices))
        face = add(struct.pack('<HHIHHHHH', flags, color, ip, len(indices),
                               0, 0, 0, 0))
        struct.pack_into('<BBHiihhIhhI', payloads, hdr - base, 3, 0, 0, 0, 1000,
                         nvert, 0, vptr, 1, 1, face)
        return hdr

    stars = add_lod(flags, 0, [0, 0, 0, span, 0, 0, 0, span, 0], [0, 1, 2])
    gone = add_lod(0x82, 1, [0, 0, 0, 2, 0, 0, 0, 2, 0], [0, 1, 2])
    struct.pack_into('<IIHIHI', buf, 0, magic, 0x14, len(syms), 0, 2, 0)
    struct.pack_into('<BBHHHIIIII', buf, 0x14, 1, 0, 0, 2, 0, 2, 0x34, 0, 0, 0)
    struct.pack_into('<9i', buf, 0x34, one, 0, one, 0, one, 0, 0, 0, 0x7C)
    struct.pack_into('<9i', buf, 0x58, one, 0, one, 0, one, 0, 0, 0, 0x9C)
    struct.pack_into('<BBHHH', buf, 0x7C, 2, 0, syms.index(b'stars\0'), 0, 0)
    struct.pack_into('<III', buf, 0x7C + 0x14, stars, 0, 0)
    struct.pack_into('<BBHHH', buf, 0x9C, 2, 0, syms.index(b'gone\0'), 0, 0)
    struct.pack_into('<III', buf, 0x9C + 0x14, gone, 0, 0)
    footer = add(struct.pack('<BBBBH', 255, 255, 255, 1, 0))
    add(struct.pack('<BBBBH', 255, 0, 0, 0, 0))
    symoff = add(syms)
    struct.pack_into('<IIHIHI', buf, 0, magic, 0x14, len(syms), symoff, 2, footer)
    return bytes(buf) + bytes(payloads)


def run_viewer(args, env=None):
    proc = subprocess.run(args, capture_output=True, text=True, env=env)
    if proc.returncode != 0:
        raise AssertionError('exit %s\n%s%s' % (proc.returncode, proc.stdout, proc.stderr))
    return proc


def assert_pixel(rows, xy, color, label):
    x, y = xy
    if rows[y][x] != color:
        raise AssertionError('%s pixel %s is not %s' % (label, rows[y][x], color))


def count_color(rows, color):
    return sum(pixel == color for row in rows for pixel in row)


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
        obj_proc = run_viewer([viewer, str(root / 'quad.obj'), '--size', '64x48',
                               '--snapshot', str(snapshot)])
        if 'renderer: ' not in obj_proc.stdout:
            raise AssertionError('no renderer line\n%s' % obj_proc.stdout)
        rows = read_bmp(snapshot)
        soft = root / 'soft.bmp'
        soft_proc = run_viewer([viewer, str(root / 'quad.obj'), '--software',
                                '--size', '64x48', '--snapshot', str(soft)])
        if 'renderer: software\n' not in soft_proc.stdout:
            raise AssertionError(soft_proc.stdout)
        soft_rows = read_bmp(soft)
        db_path = root / 'quad.db'
        db_path.write_bytes(build_quad_db())
        red = root / 'red.bmp'
        proc = run_viewer([viewer, str(db_path), 'red', '--size', '64x48',
                           '--snapshot', str(red)])
        if 'red lod 0: 4 vertices, 2 triangles' not in proc.stdout:
            raise AssertionError(proc.stdout)
        if 'renderer: ' not in proc.stdout:
            raise AssertionError('no renderer line\n%s' % proc.stdout)
        red_rows = read_bmp(red)
        green = root / 'green.bmp'
        run_viewer([viewer, str(db_path), 'red', '--lod', '1', '--size', '64x48',
                    '--snapshot', str(green)])
        green_rows = read_bmp(green)
        blue = root / 'blue.bmp'
        run_viewer([viewer, str(db_path), 'green', '--size', '64x48',
                    '--snapshot', str(blue)])
        blue_rows = read_bmp(blue)
        # The two leaves sort in the opposite order from their placement.
        # Only the first has LOD 1. Both must draw into one framebuffer.
        group = bytearray(build_quad_db())
        struct.pack_into('<i', group, 0x34 + 20, -2)
        struct.pack_into('<i', group, 0x58 + 20, 2)
        scene_db = root / 'scene.db'
        scene_db.write_bytes(group)
        listing = run_viewer([viewer, str(scene_db), '--list-groups'])
        if listing.stdout.splitlines() != ['root']:
            raise AssertionError(listing.stdout)
        for backend in ([], ['--software']):
            proc = run_viewer([viewer, str(scene_db), '--group', 'root', '--lod', '1',
                               '--size', '160x120', '--snapshot', str(snapshot)] + backend)
            if 'root: 2 instances, 2 meshes' not in proc.stdout:
                raise AssertionError(proc.stdout)
            scene_rows = read_bmp(snapshot)
            assert_pixel(scene_rows, (59, 51), (0, 255, 0), 'group LOD 1')
            assert_pixel(scene_rows, (104, 70), (0, 0, 255), 'group fallback LOD')
            assert_pixel(scene_rows, (80, 60), BACKGROUND, 'group gap')

            # Exactly coplanar leaves paint in placement order.
            run_viewer([viewer, str(db_path), '--group', 'root', '--size', '160x120',
                        '--snapshot', str(snapshot)] + backend)
            layered = read_bmp(snapshot)
            assert_pixel(layered, (80, 60), (0, 0, 255), 'last coplanar quad')
            if count_color(layered, RED):
                raise AssertionError('first quad showed through its overlay')

            # A two-sided base and a one-sided marking share a mesh.
            # Grouping by sidedness would submit the red base last.
            layered_db = root / 'layers.db'
            layered_db.write_bytes(build_quad_db(marking=True))
            run_viewer([viewer, str(layered_db), 'red', '--size', '160x120',
                        '--snapshot', str(snapshot)] + backend)
            layered = read_bmp(snapshot)
            assert_pixel(layered, (80, 60), (0, 255, 0), 'one-sided marking')
            if count_color(layered, RED):
                raise AssertionError('two-sided base showed through marking')

            # Isolate red as the foreground, blue as the terrain.
            foreground = bytearray(build_quad_db())
            struct.pack_into('<H', foreground, 0x14 + 4, 1)
            front = root / 'front.db'
            front.write_bytes(foreground)
            behind = bytearray(build_quad_db())
            struct.pack_into('<H', behind, 0x14 + 4, 1)
            struct.pack_into('<I', behind, 0x14 + 12, 0x58)
            struct.pack_into('<i', behind, 0x58 + 28, -1)
            terrain = root / 'terrain.db'
            terrain.write_bytes(behind)
            run_viewer([viewer, str(front), '--group', 'root', '--terrain', str(terrain),
                        '--size', '160x120', '--snapshot', str(snapshot)] + backend)
            assert_pixel(read_bmp(snapshot), (80, 60), RED, 'group depth')

            # Expand the rear blue quad across the eye plane. Its clipped
            # edges should surround the red quad without obscuring it.
            lod = struct.unpack_from('<I', behind, 0x9C + 0x14)[0]
            verts = struct.unpack_from('<I', behind, lod + 0x10)[0]
            struct.pack_into('<12h', behind, verts, -64, -64, 0, 64, -64, 0,
                             64, 64, 0, -64, 64, 0)
            terrain.write_bytes(behind)
            run_viewer([viewer, str(front), '--group', 'root', '--terrain', str(terrain),
                        '--size', '160x120', '--snapshot', str(snapshot)] + backend)
            clipped = read_bmp(snapshot)
            assert_pixel(clipped, (80, 60), RED, 'foreground')
            assert_pixel(clipped, (20, 90), (0, 0, 255), 'clipped terrain')
            # The same plane, with very different triangulation and
            # clipping, must still show a solid red surface.
            struct.pack_into('<i', behind, 0x58 + 28, 0)
            terrain.write_bytes(behind)
            run_viewer([viewer, str(front), '--group', 'root', '--terrain', str(terrain),
                        '--size', '160x120', '--snapshot', str(snapshot)] + backend)
            overlay = read_bmp(snapshot)
            if count_color(overlay, RED) != count_color(clipped, RED):
                raise AssertionError('coplanar terrain broke through the foreground')

            # A horizontal point array lies exactly on a sloping screen
            # projection of the ground. Raise the ground to hide it.
            lights = bytearray(build_quad_db())
            for offset, e in [(0x7C, 800), (0x9C, 100)]:
                lod = struct.unpack_from('<I', lights, offset + 20)[0]
                verts = struct.unpack_from('<I', lights, lod + 16)[0]
                struct.pack_into('<12h', lights, verts, -e, 0, -e, -e, 0, e,
                                 e, 0, e, e, 0, -e)
            face = struct.unpack_from('<I', lights, lod + 24)[0]
            struct.pack_into('<H', lights, face, 0xA5)
            for ground_y, expected in [(0, 36), (40, 0)]:
                struct.pack_into('<i', lights, 0x34 + 24, ground_y)
                front.write_bytes(lights)
                run_viewer([viewer, str(front), '--group', 'root', '--size', '320x240',
                            '--snapshot', str(snapshot)] + backend)
                blue_pixels = count_color(read_bmp(snapshot), (0, 0, 255))
                if blue_pixels != expected:
                    raise AssertionError('ground height %d showed %d light pixels, expected %d'
                                         % (ground_y, blue_pixels, expected))
        # Two transforms referencing one leaf share one uploaded mesh.
        shared = bytearray(group)
        struct.pack_into('<I', shared, 0x58 + 32, 0x7C)
        scene_db.write_bytes(shared)
        proc = run_viewer([viewer, str(scene_db), '--group', 'root', '--size', '160x120',
                           '--snapshot', str(snapshot)])
        if 'root: 2 instances, 1 mesh' not in proc.stdout:
            raise AssertionError(proc.stdout)
        shared_rows = read_bmp(snapshot)
        assert_pixel(shared_rows, (59, 51), RED, 'first instance')
        assert_pixel(shared_rows, (104, 70), RED, 'second instance')

        # A polygon whose script begins with a waypoint is a route.
        route = bytearray(group)
        symoff = struct.unpack_from('<I', route, 10)[0]
        route[symoff + 9:symoff + 12] = b'V1\0'
        leaf = len(route)
        route.extend(route[0x9C:0xBC] + bytes(4))
        struct.pack_into('<I', route, 0x58 + 32, leaf)
        struct.pack_into('<H', route, leaf + 6, 1)
        struct.pack_into('<I', route, leaf + 32, len(route))
        route.extend(struct.pack('<I', 9))
        scene_db.write_bytes(route)
        proc = run_viewer([viewer, str(scene_db), '--group', 'root', '--software',
                           '--size', '160x120', '--snapshot', str(snapshot)])
        if 'root: 1 instance, 1 mesh' not in proc.stdout:
            raise AssertionError(proc.stdout)
        assert_pixel(read_bmp(snapshot), (80, 60), RED, 'route excluded')
        # Scripted runway hit boxes are visible only in the leaf browser.
        marker = bytearray(route)
        names = b'hits\0kill\0detectable\0class\0debris\0'
        names_at = len(marker) - symoff
        marker.extend(names)
        struct.pack_into('<H', marker, 8, len(marker) - symoff)

        def token(name, args=0):
            return (args << 16) | (names_at + names.index(name))

        lod = struct.unpack_from('<I', marker, leaf + 20)[0]
        verts = struct.unpack_from('<I', marker, lod + 16)[0]
        struct.pack_into('<12h', marker, verts, -1, 0, -1, -1, 0, 1,
                         1, 0, 1, 1, 0, -1)
        for count, words in [
            (3, [token(b'hits', 1), 50, token(b'kill'), 5]),
            (5, [token(b'detectable'), token(b'class', 1), 9,
                 token(b'hits', 1), 0, token(b'debris'), 5]),
        ]:
            struct.pack_into('<H', marker, leaf + 6, count)
            struct.pack_into('<I', marker, leaf + 32, len(marker))
            marker.extend(struct.pack('<%dI' % len(words), *words))
            scene_db.write_bytes(marker)
            proc = run_viewer([viewer, str(scene_db), '--group', 'root', '--software',
                               '--size', '160x120', '--snapshot', str(snapshot)])
            if 'root: 1 instance, 1 mesh' not in proc.stdout:
                raise AssertionError(proc.stdout)
            run_viewer([viewer, str(scene_db), 'V1', '--software',
                        '--size', '160x120', '--snapshot', str(snapshot)])
            if not count_color(read_bmp(snapshot), (0, 0, 255)):
                raise AssertionError('missing trigger quad in leaf browser')
        for args in (['--group', 'missing'], ['red', '--group', 'root'],
                     ['--terrain', str(scene_db)]):
            proc = subprocess.run([viewer, str(db_path), '--snapshot', str(snapshot)] + args,
                                  capture_output=True, text=True)
            if proc.returncode == 0:
                raise AssertionError('unexpectedly accepted %s' % args)
        resized = root / 'resized.bmp'
        env = os.environ.copy()
        env['SDL_VIDEODRIVER'] = 'dummy'
        env['SDL_RENDER_DRIVER'] = 'software'
        run_viewer([viewer, str(root / 'quad.obj'), '--size', '64x48',
                    '--resize', '120x80', '--snapshot', str(resized)], env)
        resized_rows = read_bmp(resized)
        wire_soft = root / 'wire-soft.bmp'
        run_viewer([viewer, str(root / 'quad.obj'), '--software', '--wireframe',
                    '--size', '64x48', '--snapshot', str(wire_soft)])
        wire_soft_rows = read_bmp(wire_soft)
        wire_gl = root / 'wire-gl.bmp'
        run_viewer([viewer, str(root / 'quad.obj'), '--wireframe',
                    '--size', '64x48', '--snapshot', str(wire_gl)])
        wire_gl_rows = read_bmp(wire_gl)
        points = root / 'points.db'
        star_snap = root / 'stars.bmp'
        for flags, span, size in [(0xC1, 100, 1), (0xE1, 100, 2), (0xA5, 100, 3),
                                  (0xA5, 2800, 2), (0xA5, 6000, 1)]:
            points.write_bytes(build_point_db(flags, span))
            for backend in ([], ['--software']):
                star_proc = run_viewer([viewer, str(points), 'stars', '--size', '160x120',
                                        '--snapshot', str(star_snap)] + backend)
                if 'stars lod 0: 3 vertices, 0 triangles, 3 points' not in star_proc.stdout:
                    raise AssertionError(star_proc.stdout)
                white = count_color(read_bmp(star_snap), (255, 255, 255))
                if white != 3 * size * size:
                    raise AssertionError('point size %d painted %d pixels\n%s' %
                                         (size, white, star_proc.stdout))
        gone_snap = root / 'gone.bmp'
        gone_proc = run_viewer([viewer, str(points), 'gone', '--software',
                                '--size', '64x48', '--snapshot', str(gone_snap)])
        if 'gone lod 0: 3 vertices, 1 triangles' not in gone_proc.stdout:
            raise AssertionError(gone_proc.stdout)
        gone_rows = read_bmp(gone_snap)
        missing = subprocess.run([viewer, str(db_path), 'nope', '--snapshot',
                                  str(root / 'missing.bmp')],
                                 capture_output=True, text=True)
        absent = subprocess.run([viewer, str(db_path), 'green', '--lod', '1',
                                 '--snapshot', str(root / 'absent.bmp')],
                                capture_output=True, text=True)
    if rows[0][0] != BACKGROUND:
        raise AssertionError('corner pixel %s is not the background' % (rows[0][0],))
    cx, cy = 32, 24
    if rows[cy][cx] != RED:
        raise AssertionError('centre pixel %s is not red (%s)' %
                             (rows[cy][cx], obj_proc.stdout.strip()))
    assert_pixel(soft_rows, (0, 0), BACKGROUND, 'software corner')
    assert_pixel(soft_rows, (cx, cy), RED, 'software centre')
    assert_pixel(red_rows, (0, 0), BACKGROUND, 'database corner')
    assert_pixel(red_rows, (cx, cy), RED, 'database red')
    assert_pixel(green_rows, (cx, cy), (0, 255, 0), 'database lod 1')
    assert_pixel(blue_rows, (cx, cy), (0, 0, 255), 'database green mesh')
    if (len(resized_rows), len(resized_rows[0])) != (80, 120):
        raise AssertionError('resized snapshot is %dx%d' %
                             (len(resized_rows[0]), len(resized_rows)))
    assert_pixel(resized_rows, (0, 0), BACKGROUND, 'resized corner')
    assert_pixel(resized_rows, (60, 40), RED, 'resized centre')
    solid_red = count_color(soft_rows, RED)
    for label, wire_rows in (('software wireframe', wire_soft_rows),
                             ('opengl wireframe', wire_gl_rows)):
        painted = count_color(wire_rows, RED)
        if wire_rows[0][0] != BACKGROUND:
            raise AssertionError('%s corner is %s' % (label, wire_rows[0][0]))
        if painted < 8 or painted * 3 >= solid_red:
            raise AssertionError('%s painted %d red pixels, solid painted %d' %
                                 (label, painted, solid_red))
    if count_color(gone_rows, (255, 0, 0)) < 10:
        raise AssertionError('hidden-only mesh painted nothing\n%s' %
                             gone_proc.stdout)
    if missing.returncode == 0 or 'no mesh named nope' not in missing.stderr:
        raise AssertionError('missing mesh was accepted: %s' % missing.stderr)
    if absent.returncode == 0 or 'LOD 1 is not present' not in absent.stderr:
        raise AssertionError('missing lod was accepted: %s' % absent.stderr)


if __name__ == '__main__':
    main()
