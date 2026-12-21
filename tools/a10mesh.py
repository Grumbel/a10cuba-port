#!/usr/bin/env python3
"""Extract 3D meshes from A-10 Cuba! ``*.db`` databases.

The geometry layout is documented in docs/mission-format.md. Examples:

    python3 -I tools/a10mesh.py FILE.db list
    python3 -I tools/a10mesh.py FILE.db extract a10 -o a10.obj
    python3 -I tools/a10mesh.py FILE.db extract-all -o out/ --lod 0

View a mesh without writing OBJ: ``nix run .#a10-model-viewer -- FILE.db a10``.
"""
import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a10db  # noqa: E402

LOD_OFFSETS = (0x14, 0x18, 0x1C)
FACE_SIZE = 0x12


class Color:
    def __init__(self, r, g, b, flag, group):
        self.r = r
        self.g = g
        self.b = b
        self.flag = flag
        self.group = group


class Face:
    def __init__(self, flags, color, indices, left, right, nxt, extra):
        self.flags = flags
        self.color = color
        self.indices = indices
        self.left = left
        self.right = right
        self.nxt = nxt
        self.extra = extra


class Lod:
    """One level of detail of a leaf mesh, still in file units."""

    def __init__(self, index, min_dist, max_dist, exponent, vertices, normals,
                 faces, roots):
        self.index = index
        self.min_dist = min_dist
        self.max_dist = max_dist
        self.exponent = exponent
        self.vertices = vertices
        self.normals = normals
        self.faces = faces
        self.roots = roots

    def scale(self):
        """Multiply a stored int16 by this to recover file position units."""
        exp = self.exponent
        if exp >= 0:
            return 1.0 / float(1 << exp)
        return float(1 << -exp)

    def positioned(self, xyz):
        s = self.scale()
        return (xyz[0] * s, xyz[1] * s, xyz[2] * s)


def colors(db):
    out = []
    for i in range(db.footer_count):
        r, g, b, flag, sym = struct.unpack_from(
            '<BBBBH', db.data, db.footer_off + i * 6)
        out.append(Color(r, g, b, flag, db.symbol(sym) or ''))
    return out


def _lod(db, off, index):
    data = db.data
    if off < 0 or off + 0x1C > len(data):
        raise ValueError('LOD header outside the file')
    min_dist, max_dist = struct.unpack_from('<ii', data, off + 4)
    count, exponent = struct.unpack_from('<hh', data, off + 0x0C)
    vptr = db.u32(off + 0x10)
    roots, faces = struct.unpack_from('<hh', data, off + 0x14)
    fptr = db.u32(off + 0x18)
    if count < 0 or faces < 0 or not -16 <= exponent <= 24:
        raise ValueError('implausible LOD counts')
    vend = vptr + (count + faces) * 6
    fend = fptr + faces * FACE_SIZE
    if vptr < 0 or fptr < 0 or vend > len(data) or fend > len(data):
        raise ValueError('LOD payload outside the file')
    vertices = [struct.unpack_from('<hhh', data, vptr + i * 6)
                for i in range(count)]
    normals = [struct.unpack_from('<hhh', data, vptr + (count + i) * 6)
               for i in range(faces)]
    parsed = []
    for i in range(faces):
        base = fptr + i * FACE_SIZE
        flags, color, ip, nvert, left, right, nxt, extra = struct.unpack_from(
            '<HH I HHHHH', data, base)
        if nvert < 1 or ip < 0 or ip + nvert * 2 > len(data):
            raise ValueError('face %d index list is outside the file' % i)
        indices = struct.unpack_from('<%dH' % nvert, data, ip)
        if any(ix >= count for ix in indices):
            raise ValueError('face %d indexes a missing vertex' % i)
        parsed.append(Face(flags, color, indices, left, right, nxt, extra))
    return Lod(index, min_dist, max_dist, exponent, vertices, normals,
               parsed, roots)


def lods(db, node):
    """Up to three LODs. Index 0 is the nearest, most detailed mesh."""
    found = []
    for index, disp in enumerate(LOD_OFFSETS):
        off = db.u32(node.offset + disp)
        if off:
            found.append(_lod(db, off, index))
    return found


def leaves(db):
    return [n for n in db.nodes.values() if n.kind == a10db.NODE_LEAF]


def find_leaf(db, name):
    found = [n for n in leaves(db) if n.name == name]
    if not found:
        raise SystemExit('no mesh named %r' % name)
    if len(found) > 1:
        raise SystemExit('%r matches %d leaves' % (name, len(found)))
    return found[0]


def is_sprite(face):
    """Flag bits 5 and 6 are one point per index. Bit 3 keeps a polygon fill."""
    return (face.flags & 0x60) != 0 and (face.flags & 0x08) == 0


def _outline(indices, min_count):
    idxs = list(indices)
    if len(idxs) >= 2 and idxs[0] == idxs[-1]:
        idxs.pop()
    out = []
    for ix in idxs:
        if not out or out[-1] != ix:
            out.append(ix)
    return out if len(out) >= min_count else []


def polygon(face):
    """Outline with the repeated closing index and consecutive duplicates removed."""
    if is_sprite(face):
        return []
    return _outline(face.indices, 3)


def point_indices(face):
    """Point-list indices, or an empty list when the face is a polygon."""
    if not is_sprite(face):
        return []
    return _outline(face.indices, 1)


def _mtl_name(color):
    return 'c%d' % color


def write_obj(lod, palette, obj_path, name):
    """Write one LOD as Wavefront OBJ plus a sibling MTL file."""
    mtl_path = os.path.splitext(obj_path)[0] + '.mtl'
    used = []
    seen = set()
    lines = [
        '# %s lod %d  range %d..%d  exponent %d' % (
            name, lod.index, lod.min_dist, lod.max_dist, lod.exponent),
        '# positions are file units: stored int16 * 2^(-exponent)',
        'mtllib %s' % os.path.basename(mtl_path),
        'o %s' % name,
    ]
    for xyz in lod.vertices:
        pos = lod.positioned(xyz)
        lines.append('v %.6f %.6f %.6f' % pos)
    point_count = 0
    for face in lod.faces:
        for ix in point_indices(face):
            lines.append('p %d' % (ix + 1))
            point_count += 1
    normal_ids = []
    for face, normal in zip(lod.faces, lod.normals):
        outline = polygon(face)
        if not outline:
            normal_ids.append(None)
            continue
        length = (normal[0] ** 2 + normal[1] ** 2 + normal[2] ** 2) ** 0.5
        if length == 0:
            normal_ids.append(None)
        else:
            normal_ids.append(len([n for n in normal_ids if n]) + 1)
            lines.append('vn %.6f %.6f %.6f' % (
                normal[0] / length, normal[1] / length, normal[2] / length))
        if face.color not in seen:
            seen.add(face.color)
            used.append(face.color)
    current = None
    nv = 0
    for face, nid in zip(lod.faces, normal_ids):
        outline = polygon(face)
        if not outline:
            continue
        mtl = _mtl_name(face.color)
        if mtl != current:
            lines.append('usemtl %s' % mtl)
            current = mtl
        if nid:
            refs = ' '.join('%d//%d' % (ix + 1, nid) for ix in outline)
        else:
            refs = ' '.join(str(ix + 1) for ix in outline)
        lines.append('f ' + refs)
        nv += 1
    os.makedirs(os.path.dirname(os.path.abspath(obj_path)) or '.', exist_ok=True)
    with open(obj_path, 'w', encoding='ascii') as fh:
        fh.write('\n'.join(lines) + '\n')
    mtl = []
    for color in used:
        if 0 <= color < len(palette):
            entry = palette[color]
            rgb = (entry.r / 255.0, entry.g / 255.0, entry.b / 255.0)
            group = entry.group
        else:
            rgb = (0.5, 0.5, 0.5)
            group = ''
        mtl.append('newmtl %s' % _mtl_name(color))
        if group:
            mtl.append('# %s' % group)
        mtl.append('Kd %.6f %.6f %.6f' % rgb)
        mtl.append('')
    with open(mtl_path, 'w', encoding='ascii') as fh:
        fh.write('\n'.join(mtl) + '\n')
    return nv, point_count


def _safe_name(name, used):
    cleaned = ''.join(ch if ch.isalnum() or ch in '._-' else '_' for ch in name)
    cleaned = cleaned or 'mesh'
    candidate = cleaned
    n = 2
    while candidate in used:
        candidate = '%s_%d' % (cleaned, n)
        n += 1
    used.add(candidate)
    return candidate


def _select(lod_list, index):
    for lod in lod_list:
        if lod.index == index:
            return lod
    raise SystemExit('LOD %d is not present' % index)


def _cmd_list(db, lod_index):
    rows = []
    for node in leaves(db):
        try:
            found = lods(db, node)
        except ValueError as exc:
            print('%s  unreadable (%s)' % (node.name, exc), file=sys.stderr)
            continue
        if not found:
            continue
        if lod_index is not None and all(lod.index != lod_index for lod in found):
            continue
        shown = found if lod_index is None else [lod for lod in found
                                                  if lod.index == lod_index]
        desc = '  '.join('%dv/%df@%d' % (len(lod.vertices), len(lod.faces),
                                         lod.index) for lod in shown)
        rows.append((node.name or '', desc))
    for name, desc in sorted(rows):
        print('%s  %s' % (name, desc))
    print('%d meshes' % len(rows))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('db')
    sub = ap.add_subparsers(dest='cmd', required=True)
    list_p = sub.add_parser('list', help='list mesh leaves')
    list_p.add_argument('--lod', type=int, choices=(0, 1, 2))
    ext = sub.add_parser('extract', help='write one mesh as OBJ')
    ext.add_argument('name')
    ext.add_argument('-o', '--output', required=True)
    ext.add_argument('--lod', type=int, default=0, choices=(0, 1, 2))
    all_p = sub.add_parser('extract-all', help='write every mesh as OBJ')
    all_p.add_argument('-o', '--output', required=True)
    all_p.add_argument('--lod', type=int, default=0, choices=(0, 1, 2))
    args = ap.parse_args(argv)
    db = a10db.Database.open(args.db)
    if args.cmd == 'list':
        _cmd_list(db, args.lod)
        return 0
    palette = colors(db)
    if args.cmd == 'extract':
        node = find_leaf(db, args.name)
        lod = _select(lods(db, node), args.lod)
        count, points = write_obj(lod, palette, args.output, node.name)
        print('%s lod %d: %d vertices, %d polygons, %d points -> %s' % (
            node.name, lod.index, len(lod.vertices), count, points, args.output))
        return 0
    os.makedirs(args.output, exist_ok=True)
    used = set()
    written = 0
    for node in leaves(db):
        found = lods(db, node)
        lod = next((item for item in found if item.index == args.lod), None)
        if lod is None or not lod.vertices:
            continue
        filename = _safe_name(node.name or 'mesh', used) + '.obj'
        write_obj(lod, palette, os.path.join(args.output, filename),
                  node.name or 'mesh')
        written += 1
    print('wrote %d meshes to %s' % (written, args.output))
    return 0


if __name__ == '__main__':
    sys.exit(main())
