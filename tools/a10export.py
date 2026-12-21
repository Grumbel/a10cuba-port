#!/usr/bin/env python3
"""Export an A-10 Cuba! ``*.db`` database as editable text.

The dump covers the whole file, not one mission: the symbol table, the
colour footer, every scene-graph node (models, terrain, ordnance and
scenarios), property and script tokens, and every mesh LOD. Bytes that no
known structure claims are written as ``gap`` records.

    python3 -I tools/a10export.py FILE.db
    python3 -I tools/a10export.py FILE.db -o FILE.a10t

``rot`` is the stored placement. ``heading`` is derived from it. ``word``
values are raw header fields. See docs/mission-format.md.
"""
import argparse
import bisect
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a10db  # noqa: E402
import a10mesh  # noqa: E402

_BARE = re.compile(r'[A-Za-z_][A-Za-z0-9_~]*\Z')
_HEADER = """\
# A-10 Cuba! database text dump, version 1.
# Nodes are listed once, in file order. A child ref points at another node.
# rot packs a u16 flag and nine signed Q14 matrix entries into five words.
# heading is the angle of the local X axis in the XZ plane, in degrees.
# aux counts property or script tokens, excluding their arguments.
# word values are the raw header fields that are not pointers.
# gap records are bytes that no known structure claims.
"""


def quote_name(name):
    """Bare when the name is a plain identifier, otherwise a quoted literal."""
    if _BARE.match(name):
        return name
    out = ['"']
    for ch in name:
        code = ord(ch)
        if ch in '\\"':
            out.append('\\' + ch)
        elif ch == '\n':
            out.append('\\n')
        elif ch == '\r':
            out.append('\\r')
        elif ch == '\t':
            out.append('\\t')
        elif code < 32 or code > 126:
            out.append('\\x%02x' % code)
        else:
            out.append(ch)
    out.append('"')
    return ''.join(out)


def _hex_off(value):
    return '0x%x' % value


def _hex32(value):
    return '0x%08x' % (value & 0xffffffff)


def _signed(word):
    return word - (1 << 32) if word >= 1 << 31 else word


def _span_end(db, start):
    bounds = db._boundaries()
    index = bisect.bisect_right(bounds, start)
    if index >= len(bounds):
        return None
    return bounds[index]


def _merge(spans):
    spans = sorted((a, b) for a, b in spans if b > a)
    out = []
    for start, end in spans:
        if out and start <= out[-1][1]:
            if end > out[-1][1]:
                out[-1][1] = end
        else:
            out.append([start, end])
    return out


def _stream_spans(db, start):
    """Whole words of a token stream, stopping at the next known structure."""
    end = _span_end(db, start)
    if end is None or end <= start:
        return []
    word_end = start + ((end - start) // 4) * 4
    if word_end <= start:
        return []
    return [(start, word_end)]


def unclaimed(db):
    """(offset, length) of bytes no parsed structure covers."""
    spans = [(0, 0x14), (db.symoff, db.symoff + db.symsz)]
    if db.footer_count:
        spans.append((db.footer_off, db.footer_off + db.footer_count * 6))
    for node in db.nodes.values():
        if node.kind == a10db.NODE_GROUP:
            spans.append((node.offset, node.offset + 0x20))
            if node.count and node.child_array:
                spans.append((node.child_array,
                              node.child_array + node.count * a10db.CHILD_SIZE))
            if node.prop_ptr:
                spans.extend(_stream_spans(db, node.prop_ptr))
            continue
        if node.kind != a10db.NODE_LEAF:
            spans.append((node.offset, node.offset + 0x20))
            continue
        spans.append((node.offset, node.offset + 0x24))
        script = db.u32(node.offset + 0x20)
        if script:
            spans.extend(_stream_spans(db, script))
        for disp in a10mesh.LOD_OFFSETS:
            off = db.u32(node.offset + disp)
            if not off:
                continue
            try:
                lod = a10mesh._lod(db, off, 0)
            except ValueError:
                continue
            spans.append((off, off + 0x1c))
            vptr = db.u32(off + 0x10)
            fptr = db.u32(off + 0x18)
            spans.append((vptr, vptr + (len(lod.vertices) + len(lod.faces)) * 6))
            spans.append((fptr, fptr + len(lod.faces) * a10mesh.FACE_SIZE))
            for index, _face in enumerate(lod.faces):
                base = fptr + index * a10mesh.FACE_SIZE
                ip = db.u32(base + 4)
                nvert = struct.unpack_from('<H', db.data, base + 8)[0]
                spans.append((ip, ip + nvert * 2))
    covered = _merge(spans)
    gaps = []
    cursor = 0
    for start, end in covered:
        if start > cursor:
            gaps.append((cursor, start - cursor))
        cursor = max(cursor, end)
    if cursor < len(db.data):
        gaps.append((cursor, len(db.data) - cursor))
    return gaps


def _name(by_off, sid):
    if sid in by_off:
        return quote_name(by_off[sid])
    return '#%d' % sid


def _heading(transform):
    degrees = transform.heading_deg
    if abs(degrees) < 5e-4:
        degrees = 0.0
    return '%.3f' % degrees


def _raw_lines(words):
    lines = []
    for start in range(0, len(words), 8):
        chunk = ' '.join(_hex32(word) for word in words[start:start + 8])
        lines.append('    raw ' + chunk)
    return lines


def _token_block(title, tokens, rest):
    if not tokens and not rest:
        return []
    lines = ['  ' + title]
    for name, args in tokens:
        if args:
            lines.append('    %s %s' % (
                quote_name(name), ' '.join(str(arg) for arg in args)))
        else:
            lines.append('    %s' % quote_name(name))
    lines.extend(_raw_lines(rest))
    return lines


def _lod_block(db, off, index):
    lines = ['  lod %d' % index, '    at %s' % _hex_off(off)]
    try:
        lod = a10mesh._lod(db, off, index)
    except ValueError as exc:
        lines.append('    unreadable %s' % exc)
        return lines
    mark = struct.unpack_from('<H', db.data, off + 2)[0]
    lines.append('    kind %d' % db.data[off])
    lines.append('    flags %d' % db.data[off + 1])
    lines.append('    u16 0x02 0x%04x' % mark)
    lines.append('    distance %d %d' % (lod.min_dist, lod.max_dist))
    lines.append('    exponent %d' % lod.exponent)
    lines.append('    roots %d' % lod.roots)
    for x, y, z in lod.vertices:
        lines.append('    v %d %d %d' % (x, y, z))
    for x, y, z in lod.normals:
        lines.append('    n %d %d %d' % (x, y, z))
    for face in lod.faces:
        indices = ' '.join(str(ix) for ix in face.indices)
        lines.append('    f 0x%04x %d 0x%04x %d %d %d %s' % (
            face.flags, face.color, face.extra, face.left, face.right,
            face.nxt, indices))
    return lines


def _gap_block(db, gaps):
    lines = []
    for start, length in gaps:
        lines.append('gap %s %d' % (_hex_off(start), length))
        blob = db.data[start:start + length]
        for offset in range(0, len(blob), 16):
            chunk = blob[offset:offset + 16]
            lines.append('  ' + ' '.join('%02x' % byte for byte in chunk))
    return lines


def export_text(db):
    """Full text dump of an open database, including unclaimed bytes."""
    lines = [_HEADER.rstrip('\n'), '', 'a10db-text 1',
             'file-size %d' % len(db.data), '', 'header',
             '  magic 0x%08x' % db.u32(0),
             '  root %s' % _hex_off(db.data_off),
             '  symbols %s %d' % (_hex_off(db.symoff), db.symsz),
             '  colors %s %d' % (_hex_off(db.footer_off), db.footer_count),
             '']
    entries, tail = db.symbol_entries()
    by_off = dict(entries)
    for offset, text in entries:
        lines.append('symbol %s %s' % (_hex_off(offset), quote_name(text)))
    if tail:
        lines.append('symbol-tail %d' % len(tail))
        for offset in range(0, len(tail), 16):
            chunk = tail[offset:offset + 16]
            lines.append('  ' + ' '.join('%02x' % byte for byte in chunk))
    lines.append('')
    for index, color in enumerate(a10mesh.colors(db)):
        lines.append('color %d %d %d %d %d %s' % (
            index, color.r, color.g, color.b, color.flag,
            quote_name(color.group)))
    lines.append('')

    for node in sorted(db.nodes.values(), key=lambda item: item.offset):
        sid = struct.unpack_from('<H', db.data, node.offset + 2)[0]
        shown = _name(by_off, sid)
        if node.kind == a10db.NODE_GROUP:
            kind = 'group'
        elif node.kind == a10db.NODE_LEAF:
            kind = 'leaf'
        else:
            kind = 'kind %d' % node.kind
        lines.append('node %s %s %s' % (_hex_off(node.offset), kind, shown))
        lines.append('  flags %d' % node.flags)
        lines.append('  count %d' % node.count)
        lines.append('  aux %d' % node.aux)
        if node.kind == a10db.NODE_GROUP:
            for disp in (0x08, 0x14, 0x18, 0x1c):
                lines.append('  word 0x%02x %d' % (
                    disp, _signed(db.u32(node.offset + disp))))
            lines.append('  ptr child %s' % _hex_off(node.child_array))
            lines.append('  ptr prop %s' % _hex_off(node.prop_ptr))
            if node.prop_ptr:
                end = _span_end(db, node.prop_ptr)
                if end is not None:
                    tokens, rest = db.decode_span(node.prop_ptr, end, node.aux)
                    lines.extend(_token_block('prop', tokens, rest))
            for transform, child in node.children:
                child_sid = struct.unpack_from(
                    '<H', db.data, child.offset + 2)[0]
                lines.append('  child')
                lines.append('    ref %s %s' % (
                    _hex_off(child.offset), _name(by_off, child_sid)))
                lines.append('    rot %s' % ' '.join(
                    _hex32(word) for word in transform.words[:5]))
                lines.append('    pos %d %d %d' % transform.pos)
                lines.append('    heading %s' % _heading(transform))
        elif node.kind == a10db.NODE_LEAF:
            for disp in (0x08, 0x0c, 0x10):
                lines.append('  word 0x%02x %d' % (
                    disp, _signed(db.u32(node.offset + disp))))
            lod_ptrs = [db.u32(node.offset + disp) for disp in a10mesh.LOD_OFFSETS]
            script = db.u32(node.offset + 0x20)
            lines.append('  ptr lod %s' % ' '.join(
                _hex_off(ptr) for ptr in lod_ptrs))
            lines.append('  ptr script %s' % _hex_off(script))
            if script:
                end = _span_end(db, script)
                if end is not None:
                    tokens, rest = db.decode_span(script, end, node.aux)
                    lines.extend(_token_block('script', tokens, rest))
            for index, ptr in enumerate(lod_ptrs):
                if ptr:
                    lines.extend(_lod_block(db, ptr, index))
        else:
            blob = db.data[node.offset:node.offset + 0x20]
            for offset in range(0, len(blob), 16):
                chunk = blob[offset:offset + 16]
                lines.append('  ' + ' '.join('%02x' % byte for byte in chunk))
        lines.append('')

    lines.extend(_gap_block(db, unclaimed(db)))
    if lines[-1] != '':
        lines.append('')
    return '\n'.join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('db')
    parser.add_argument('-o', '--output', help='write here instead of stdout')
    args = parser.parse_args(argv)
    db = a10db.Database.open(args.db)
    text = export_text(db)
    gaps = unclaimed(db)
    if args.output:
        with open(args.output, 'w', encoding='utf-8') as handle:
            handle.write(text)
    else:
        sys.stdout.write(text)
    groups = sum(1 for node in db.nodes.values()
                 if node.kind == a10db.NODE_GROUP)
    leaves = sum(1 for node in db.nodes.values()
                 if node.kind == a10db.NODE_LEAF)
    gap_bytes = sum(length for _off, length in gaps)
    print('nodes %d (%d groups, %d leaves), symbols %d, colors %d, '
          'gaps %d (%d bytes)' % (
              len(db.nodes), groups, leaves, len(db.symbol_entries()[0]),
              db.footer_count, len(gaps), gap_bytes), file=sys.stderr)
    return 0


if __name__ == '__main__':
    sys.exit(main())
