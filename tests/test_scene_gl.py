#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later

"""Check the scene renderer with made-up messages and optional live flights."""

import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import unittest

# Somebody may touch a real gamepad while the tests run.
os.environ["SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT"] = "0x0001/0x0001"

LIVE, SCENE, BARE, PANEL = 0xa10f0005, 0xa10f000e, 0xa10f000c, 0xa10f0008
TERRAIN, FLAT, SHADOW, SOLID, BILLBOARD, SHELL, CANOPY, HILL, STARS = range(9)
HEAD, BANDS, MARKS = 46, 21, 33
LINE, DASHED, GLYPH, LADDER, MOVES, ON_LADDER = 0, 1, 2, 3, 0x100, 0x200
ON_FACE = 0x8000
LIT, UNLIT, BOTH_SIDES = 0x80, 0x84, 0x81
UNSEEN = 0x400
AHEAD, BEHIND = (1, 0, 0, 0, 1, 0, 0, 0, 1), (-1, 0, 0, 0, 1, 0, 0, 0, -1)
# Face up, and the same after a roll of 60 degrees.
LEVEL, ROLLED = (1, 0, 0, 0, 0, 1, 0, -1, 0), (0.5, 0.866, 0, 0, 0, 1, 0.866, -0.5, 0)


def shorts(*values):
    data = struct.pack(f"<{len(values)}h", *values)
    return data + bytes(-len(data) % 4)


def mesh(slot, flags, colour, normal=(0, 0, -1), size=100):
    """A square around the origin, closed by its first corner."""
    corners = [-size, -size, 0, size, -size, 0, size, size, 0, -size, size, 0]
    return (struct.pack("<4I", slot, 4 | 1 << 16, 5, 0) + shorts(*corners) +
            shorts(*(n * 16384 for n in normal)) + struct.pack("<2I", flags | 5 << 16, colour) +
            shorts(0, 1, 2, 3, 0))


def thing(slot, kind, x, y, z, axes=AHEAD):
    return (struct.pack("<I", slot | kind << 16) + shorts(*(round(a * 16384) for a in axes)) +
            struct.pack("<3iI", x, y, z, 1))


def line(kind, x0, y0, x1, y1):
    """Between two pixels of the display."""
    return struct.pack("<I", kind) + shorts(*(16 * v + 8 for v in (x0, y0, x1, y1)))


def scene(meshes, objects, marks=(), clouds=1, tv=(0,) * 7, sun=(0, 0, -1)):
    # One colour for the sky, as in a cloud. The ground begins 0.6 below the horizon.
    sky = (struct.pack("<I", 1 | 1 << 16 | clouds << 31) + shorts(3, 0x7fff, 4, -3600) + bytes(4 * 6) +
           struct.pack("<3I", 0xffffffff, 200, 128 | 256 << 16))
    # The display begins at (110, 20), in the third colour of the frame.
    hud = struct.pack("<I", len(marks)) + shorts(-50, 20, 100, 60, 160, 120) + struct.pack("<9I", 3, 0, *tv)
    colours = [200 | 100 << 8 | 40 << 16 | 1 << 24, 0 | 80 << 8 | 160 << 16,
               200 | 100 << 8 | 40 << 16 | 2 << 24, 230 << 8, 100 << 16]
    body = (shorts(*(a * 16384 for a in AHEAD)) + shorts(*(16384 * a for a in sun)) +
            struct.pack("<3i", 1000, 2000, 3000) +
            struct.pack("<3I", len(colours), len(meshes), len(objects)) +
            struct.pack("<8I", 0, 256, 20 << 16, 128, 0, 128, 0, 64) + sky + hud +
            struct.pack(f"<{len(colours)}I", *colours) + b"".join(meshes) + b"".join(objects) +
            b"".join(marks))
    return struct.pack("<3I", SCENE, len(body) // 4, len(objects)) + body


def send_frames():
    fd = int(sys.argv[sys.argv.index("--frame-fd") + 1])
    width, height = 320, 240
    palette = bytearray(1024)
    for index, rgb in [(1, (0, 0, 255)), (2, (0, 255, 0)), (3, (255, 0, 0))]:
        palette[4 * index:4 * index + 3] = bytes(rgb)
    # Principal point (160,120), focal length 160 pixels, near plane z=16.
    stream = bytearray(struct.pack("<hhhhHH", -640, -480, 40, -40, 16, 0))

    def face(priority, colour, x0, y0, x1, y1):
        stream.extend(struct.pack("<BBh", 4, colour, priority))
        for x, y in (x0, y0), (x1, y0), (x1, y1), (x0, y1):
            stream.extend(struct.pack("<hh", 4 * x, 4 * y))

    face(5, 2, 0, 0, 320, 220)          # sky
    face(12000, 3, 0, 0, 320, 240)      # the game's own world, not to be seen
    face(31000, 3, 0, 0, 320, 10)       # cockpit
    mask = bytearray(width * height)
    for y in range(height):
        mask[y * width + 100:y * width + 112] = bytes([2]) * 12     # glass

    # Squares of 32 pixels around x = 160 + 0.16 * x, y = 120 - 0.16 * y.
    first = scene(
        [mesh(7, LIT, 0), mesh(8, UNLIT, 1), mesh(9, BOTH_SIDES, 0, normal=(0, 0, 1)),
         mesh(10, UNLIT, 1, size=50), mesh(11, LIT, 2),
         mesh(12, UNLIT | ON_FACE, 1, size=50)],
        [thing(8, TERRAIN, 0, 300, 1000)])
    second = scene(
        [mesh(8, UNLIT, 1)],            # again, into the same place
        [thing(7, TERRAIN, -300, 0, 1000),
         thing(10, FLAT, -300, 0, 1000),        # in one plane, on top
         thing(7, SOLID, 0, 0, 1000, BEHIND),   # shows its back
         thing(9, SOLID, 300, 0, 1000),         # in the shade
         thing(8, SOLID, 600, 0, 1000), thing(7, SOLID, 601, 0, 1002),  # hidden
         thing(7, BILLBOARD, 600, 300, 1000),
         thing(11, SOLID, -600, 300, 1000),     # glows
         thing(8, HILL, -600, -300, 1000),
         thing(7, SOLID, 300, -300, 1000), thing(12, SOLID, 300, -300, 1001),
         thing(11, CANOPY, 0, 800, 1000),
         thing(8, SHELL, 0, 0, 1000),           # only for a headset
         thing(8, SOLID, 0, 0, -1000),          # behind the eye
         thing(8, SHADOW, 0, 700, 1000)],       # under the cockpit
        [line(LINE, 10, 5, 40, 5), line(DASHED | MOVES, 10, 10, 40, 10),
         struct.pack("<I", GLYPH) + shorts(60, 5, 1, 2) + bytes([0x81, 0x40, 0, 0]),
         line(LINE, 95, 40, 120, 40)],          # leaves the display
        # A TV of 40 pixels to the left, doubled once, that looks at the mesh in the shade.
        tv=(0x101 | 1 << 16, 76 | 20 << 16, 40 | 40 << 16, 160 | 5 << 16, 0x10000 - 150 | 60 << 16, 0, 0))
    bad = os.environ["A10_TEST_SCENE"]
    if bad == "short":
        second = struct.pack("<3I", SCENE, 27, 0) + second[12:120]
    elif bad == "corner":
        # The last vertex number of the only mesh.
        at = 12 + 4 * (HEAD + 5) + len(mesh(8, UNLIT, 1)) - 12
        second = second[:at] + shorts(0, 1, 2, 300, 0, 0) + second[at + 12:]
    elif bad == "bands":
        at = 12 + 4 * BANDS
        second = second[:at] + struct.pack("<I", 9) + second[at + 4:]
    elif bad == "slot":
        at = second.index(thing(8, SHADOW, 0, 700, 1000))
        second = second[:at] + struct.pack("<I", 5000) + second[at + 4:]
    elif bad == "clear":
        # From up high, over a ground that reaches to the horizon.
        second = scene([], [], clouds=0)
        at = 12 + 4 * 8
        second = second[:at] + struct.pack("<i", 40000) + second[at + 4:]
        at = 12 + 4 * (BANDS + 2)
        second = second[:at] + shorts(4, 0) + second[at + 4:]
    elif bad == "screen":
        at = 12 + 4 * (HEAD - 5)
        second = second[:at] + bytes(4) + second[at + 4:]
    elif bad in ("level", "rolled"):
        # A square over a wide one, with the sun straight above.
        second = scene([mesh(20, LIT, 0, size=1000), mesh(21, LIT, 0), mesh(22, UNLIT, 2)],
                       [thing(20, TERRAIN, 0, -500, 1500, LEVEL),
                        thing(21, SOLID | UNSEEN, 0, 0, 1500, ROLLED if bad == "rolled" else LEVEL),
                        thing(21, SOLID, 400, -200, 1500, LEVEL),
                        thing(22, SHADOW, -400, -490, 1500, LEVEL)], sun=(0, 1, 0))
    elif bad in ("cliff", "far", "wall"):
        # Upright and as large in the picture, but only the first is land close by.
        size, away = (28000, 40000) if bad == "far" else (9000, 12000)
        second = scene([mesh(20, LIT, 0, size=size)], [thing(20, SOLID if bad == "wall" else TERRAIN, 0, 0, away)])
    elif bad == "mark":
        second = second[:-12] + struct.pack("<I", 7) + second[-8:]
    with os.fdopen(fd, "wb") as pipe:
        # A bare frame has no picture and only the projection.
        last = (BARE, second) if bad == "bare" else (BARE, b"") if bad == "nothing" else (LIVE, second)
        for tag, message in (0xa10f0001, b""), (LIVE, first), last:
            pipe.write(message + struct.pack("<III", tag, width, height))
            pipe.write(palette)
            if tag == BARE:
                pipe.write(struct.pack("<II", 3, 128) + stream[:12])
                continue
            pipe.write(bytes([1]) * width * height)
            if tag == LIVE:
                pipe.write(struct.pack("<II", len(stream) // 4, 128) + stream + mask)


def picture(path):
    """Size and a function for the colour of a pixel of a 32-bit BMP."""
    data = path.read_bytes()
    start, = struct.unpack_from("<I", data, 10)
    w, h, _, bits = struct.unpack_from("<iiHH", data, 18)
    assert bits == 32

    def pixel(x, y):
        offset = start + 4 * ((h - 1 - y if h > 0 else y) * w + x)
        return tuple(data[offset:offset + 3][::-1])
    return (w, abs(h)), pixel


def check(host):
    with tempfile.TemporaryDirectory() as tmp:
        # The host has Python execute the synthetic producer above.
        Path(tmp, "A10Cuba.exe").write_bytes(Path(__file__).read_bytes())
        path = Path(tmp, "flight.bmp")
        args = [host, "--game-dir", tmp, "--runner", sys.executable, "--no-qemu",
                "--new-renderer", "--screen", "640x480", "--max-frames", "3", "--snapshot", path]
        env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                   A10_TEST_SCENE="")
        result = subprocess.run(args, env=env, capture_output=True, timeout=15)
        if b"OpenGL flight startup:" in result.stderr and any(
                msg in result.stderr for msg in (b"not available", b"not supported",
                                                 b"Could not create GL context")):
            print(result.stderr.decode())
            return 77
        assert result.returncode == 0, result.stderr
        size, pixel = picture(path)
        for bad in "short", "corner", "bands", "slot", "mark", "screen":
            broken = subprocess.run(args, env=dict(env, A10_TEST_SCENE=bad),
                                    capture_output=True, timeout=15)
            assert broken.returncode > 0 and b"bad scene" in broken.stderr, (bad, broken)
        clear = Path(tmp, "clear.bmp")
        subprocess.run([*args[:-1], clear], env=dict(env, A10_TEST_SCENE="clear"),
                       capture_output=True, timeout=15, check=True)
        _, outside = picture(clear)
        shadows = {}
        for name, options in ("level", ()), ("rolled", ()), ("flat", ("--flat-shadows",)):
            cast = Path(tmp, f"{name}.bmp")
            subprocess.run([*args[:-1], cast, *options], capture_output=True, timeout=15, check=True,
                           env=dict(env, A10_TEST_SCENE="level" if name == "flat" else name))
            shadows[name] = picture(cast)[1]
        specks = {}
        for name in "cliff", "far", "wall":
            land = Path(tmp, f"{name}.bmp")
            subprocess.run([*args[:-1], land], capture_output=True, timeout=15, check=True,
                           env=dict(env, A10_TEST_SCENE=name))
            get = picture(land)[1]
            greens = [get(x, y)[1] for x in range(230, 410) for y in range(50, 190)]
            plain = max(set(greens), key=greens.count)
            specks[name] = [sum(g < plain - 4 for g in greens) / len(greens),
                            sum(g > plain + 4 for g in greens) / len(greens)]
        broken = subprocess.run(args, env=dict(env, A10_TEST_SCENE="nothing"), capture_output=True, timeout=15)
        assert broken.returncode > 0 and b"without a picture" in broken.stderr, broken
        whole = Path(tmp, "bare.bmp")
        subprocess.run([*args[:-1], whole], env=dict(env, A10_TEST_SCENE="bare"),
                       capture_output=True, timeout=15, check=True)
        _, bare = picture(whole)
    # Nothing of the glass, but the same world around it.
    for x, y in (50, 200), (160, 14), (160, 230), (115, 120), (208, 120), (256, 72):
        assert bare(2 * x, 2 * y) == pixel(2 * x, 2 * y), (x, y, bare(2 * x, 2 * y), pixel(2 * x, 2 * y))
    assert bare(202, 240) == pixel(196, 240), (bare(202, 240), pixel(196, 240))
    assert size == (640, 480), size
    # Down from the top the sky gets brighter, then the ground gets its colour.
    column = [outside(20, y) for y in range(30, 440)]
    greens = [c[1] for c in column]
    horizon = max(range(len(column)), key=greens.__getitem__)
    assert 200 <= horizon + 30 <= 242, horizon
    assert greens[0] < greens[horizon] - 25, greens
    for here, there in zip(greens[212:], greens[213:]):
        assert there <= here + 1, greens
    # No edge where they meet, but clear ground below.
    assert all(abs(a - b) < 40 for a, b in zip(column[208], column[213])), column[205:216]
    assert greens[-1] < 90, greens

    # A few dots on a cliff, darker and brighter. None far away or on a building.
    assert all(0.0005 < part < 0.03 for part in specks["cliff"]), specks
    assert specks["far"] == specks["wall"] == [0, 0], specks

    def expect(x, y, colour, pixel=pixel):
        actual = pixel(2 * x, 2 * y)
        assert all(abs(a - b) <= 1 for a, b in zip(actual, colour)), (x, y, colour, actual)

    # The game's EXE adds 25 to every channel.
    lit, plain, shade = (225, 125, 65), (25, 105, 185), (125, 75, 45)
    green, blue = (25, 255, 25), (25, 25, 125)
    # Shadows are as wide as what throws them looks to the sun.
    dark = (95, 60, 39)
    for name, half in ("level", 10.7), ("rolled", 5.3), ("flat", 0):
        for x in range(145, 176):
            if abs(abs(x + 0.25 - 160) - half) > 1:
                expect(x, 173, dark if abs(x + 0.25 - 160) < half else lit, shadows[name])
        expect(160, 163, lit, shadows[name])
        expect(203, 141, lit, shadows[name])        # it is not in its own shadow
        expect(200, 173, lit if name == "flat" else dark, shadows[name])
        # The game's own shadow, instead of ours.
        expect(117, 172, (125, 75, 45) if name == "flat" else lit, shadows[name])
    expect(50, 200, green)
    expect(50, 5, green)        # not the game's cockpit
    expect(160, 5, shade)       # but ours
    expect(160, 14, green)      # over the game's own shadow, which is not drawn
    expect(160, 230, blue)      # the ground
    # A little of itself and of the game's haze, the rest is the sky.
    expect(64, 168, (55, 198, 49))
    expect(125, 120, lit)
    expect(115, 120, plain)     # the marking on it
    expect(160, 120, green)     # culled
    expect(160, 72, green)      # gone since the first frame
    expect(208, 120, shade)
    expect(256, 120, plain)     # in front of a lit one
    expect(256, 72, lit)
    expect(208, 168, plain)     # belongs on the face, though a little behind
    expect(195, 168, lit)
    expect(64, 72, (125, 75, 45))       # by its own table
    expect(98, 120, lit)
    expect(101, 120, (125, 75, 65))     # c / 2 and a little blue, through the glass
    for x, y in (18, 67), (45, 95), (12, 90):
        expect(x, y, (75, 50, 55))      # the shade behind such glass, on the TV
    expect(11, 61, green)       # its corner
    assert min(pixel(48, 144)) > 120, pixel(48, 144)     # a mark
    ink = (255, 0, 0)          # as it is in the palette
    for x, y, there in [(120, 25, 1), (150, 25, 1), (118, 25, 0), (152, 25, 0), (130, 27, 0),
                        (121, 30, 1), (123, 30, 0), (125, 30, 1), (170, 25, 1), (171, 25, 0),
                        (177, 25, 1), (171, 26, 1), (170, 26, 0), (209, 60, 1), (212, 60, 0)]:
        # Nothing red is there otherwise.
        assert (max(abs(a - b) for a, b in zip(pixel(2 * x, 2 * y), ink)) <= 1) == bool(there), (
            x, y, there, pixel(2 * x, 2 * y))
    return 0


ROOT = Path(__file__).resolve().parents[1]
GAME = Path(os.environ.get("A10_CUBA_DATA_DIR", ROOT / "data/disc/A-10Cuba"))
RUNNER = Path(os.environ.get("A10_PE32_RUNNER", ROOT / "build/a10-pe32-native"))
HOST = ROOT / "build/a10-sdl-host"


@unittest.skipUnless(RUNNER.is_file() and shutil.which("qemu-i386")
                     and (GAME / "A10Cuba.exe").is_file() and (GAME / "A10Sim.dll").is_file(),
                     "requires i386 runner, qemu-i386 and game files")
class SceneTests(unittest.TestCase):

    def messages(self, count, mission=5, inputs_at=None, panels=None, files=GAME):
        """The first messages of a mission. INPUTS_AT are records to send after so many
        messages. PANELS gets (top, shake) of each frame with instruments."""
        read_fd, write_fd = os.pipe()
        keys, send = os.pipe2(os.O_NONBLOCK)
        with (os.fdopen(read_fd, "rb") as frames, os.fdopen(write_fd, "wb") as output,
              os.fdopen(keys, "rb") as inputs, os.fdopen(send, "wb", buffering=0) as events,
              subprocess.Popen(
                  ["qemu-i386", RUNNER, files / "A10Cuba.exe", files / "A10Sim.dll",
                   "--run-entry", "--auto-accept", "--mission", str(mission), "--screen", "640x480",
                   "--opengl", "--frame-fd", str(write_fd), "--input-fd", "0"],
                  pass_fds=(write_fd,), stdin=inputs,
                  stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as game):
            output.close()
            found, before, asked, shake = [], None, False, None
            limit = threading.Timer(30, game.kill)
            try:
                limit.start()
                while len(found) < count:
                    tag, w, h = struct.unpack("<III", frames.read(12))
                    if tag == 0xa10f0002:
                        events.write(struct.pack("<4I", 7, w, 0, 0))
                    elif tag == 0xa10f0003:
                        if w == 2:
                            frames.read(h * struct.unpack("<III", frames.read(12))[0] * 4)
                    elif tag == SCENE:
                        found.append(struct.unpack(f"<{w}I", frames.read(4 * w)))
                        for record in (inputs_at or {}).get(len(found), ()):
                            events.write(struct.pack("<4I", *record))
                    elif tag == PANEL:
                        shake = struct.unpack("<2h", frames.read(4 * w)[12:16])
                    else:
                        frames.read(1024 + (w * h if tag != BARE else 0))
                        if tag in (LIVE, BARE):
                            words = frames.read(4 * struct.unpack("<II", frames.read(8))[0])
                            if tag == LIVE:
                                frames.read(w * h)
                            if shake is not None and panels is not None:
                                panels.append((-struct.unpack("<2h", words[:4])[1] / 4, shake))
                        # Each message belongs to the live frame after it.
                        self.assertTrue(before not in (SCENE, PANEL) or tag in (LIVE, BARE, PANEL))
                    before = tag
                    if tag == LIVE and not asked:
                        # Options before the flight are lost.
                        events.write(struct.pack("<4I", 9, 2, 2, 0))
                        if panels is not None:
                            events.write(struct.pack("<4I", 9, 5, 1, 0))
                        asked = True
            finally:
                limit.cancel()
                game.kill()
        return found

    def test_scenery_all_round(self):
        """Not only ahead: a head can turn."""
        words = self.messages(30, mission=1)[-1]
        camera = struct.unpack("<9h", struct.pack("<5I", *words[:5])[:18])
        behind = 0
        for at in range(len(words) - 10 * words[12] if not words[MARKS] else 0, len(words), 10):
            self.assertFalse(words[MARKS])
            place = struct.unpack("<3i", struct.pack("<3I", *words[at + 6:at + 9]))
            ahead = sum(a * b for a, b in zip(camera[6:], place)) / 16384
            behind += words[at] >> 16 in (SOLID, BILLBOARD) and -30000 < ahead < -500
        self.assertGreater(behind, 20)

    def test_shell_that_is_missing(self):
        """The Mac missions have none for the view ahead, and still need our cockpit."""
        with tempfile.TemporaryDirectory() as directory:
            files = Path(directory, "game")
            shutil.copytree(GAME, files)
            models = files / "Missions/CubaModels.db"
            data = models.read_bytes()
            self.assertEqual(data.count(b"a10cpito14\0"), 1)
            models.chmod(0o644)
            models.write_bytes(data.replace(b"a10cpito14\0", b"a10cpito13\0"))
            words = self.messages(12, files=files)[-1]
        self.assertFalse(words[MARKS])
        kinds = [word >> 16 for word in words[len(words) - 10 * words[12]::10]]
        self.assertEqual(kinds.count(CANOPY), 1)

    def test_panel_in_a_stall(self):
        """The view shakes, the place of the panel in it does not."""
        inputs = {10: [(1, 0x41, 1, 0)], 13: [(1, 0x41, 0, 0), (1, 0xbd, 1, 0)], 60: [(1, 0xbd, 0, 0)],
                  30: [(2, 320, 460, 0)]}
        panels = []
        self.messages(420, mission=2, inputs_at=inputs, panels=panels)
        self.assertGreater(len({top for top, _ in panels}), 3, "it never shook")
        self.assertEqual(len({top - shake[1] for top, shake in panels}), 1)

    def test_ladder_of_the_hud(self):
        """It goes from step to step by pitch and roll alone, also in a curve."""
        def pairs(word):
            return struct.unpack("<2h", struct.pack("<I", word))

        def read(words):
            """The ladder, the lines on it and the heading."""
            at = HEAD + words[10]
            for _ in range(words[11]):
                sizes, indices = words[at + 1:at + 3]
                vertices, faces = sizes & 0xffff, sizes >> 16
                at += 4 + (3 * vertices + 1) // 2 + (3 * faces + 1) // 2 + 2 * faces + (indices + 1) // 2
            at += 10 * words[12]
            ladder, lines = None, []
            for _ in range(words[MARKS]):
                flags, first, second = words[at:at + 3]
                at += 3
                if flags & 0xff == GLYPH:
                    at += ((second & 0xff) * (second >> 16) + 3) // 4
                elif flags & 0xff == LADDER:
                    ladder = (*pairs(first), *(a * math.tau / 65536 for a in pairs(second)),
                              (flags >> 16) / math.tau, (flags >> 8 & 0xff) / 256)
                elif flags & ON_LADDER:
                    lines.append([v / 16 for v in pairs(first) + pairs(second)])
            self.assertEqual(at, len(words))
            ahead = struct.unpack("<9h", struct.pack("<5I", *words[:5])[:18])[6:]
            return ladder, lines, math.atan2(ahead[0], ahead[2])

        def move(old, new, x, y):
            x, y = x - old[0], y - old[1]
            c, s = math.cos(old[3]), math.sin(old[3])
            x, y = c * x + s * y, c * y - s * x + (new[2] - old[2]) * new[4] + old[5] - new[5]
            c, s = math.cos(new[3]), math.sin(new[3])
            return new[0] + c * x - s * y, new[1] + s * x + c * y

        keys = [(1, 0x30, 1, 0)], [(1, 0x30, 0, 0)]
        inputs = {10 + 8 * i: keys[i % 2] for i in range(6)}
        inputs[58], inputs[61] = [(1, 0x41, 1, 0)], [(1, 0x41, 0, 0)]      # no autopilot
        inputs[70] = [(2, 420, 300, 0)]
        steps = [read(words) for words in self.messages(160, mission=2, inputs_at=inputs)]
        off, rolls, turns = [], [], []
        for (old, before, was), (new, now, heading) in zip(steps, steps[1:]):
            if not old or not new or old[4] != new[4]: continue
            rolls.append(abs(math.remainder(new[3] - old[3], math.tau)))
            turns.append(abs(math.remainder(heading - was, math.tau)))
            if rolls[-1] < 0.01: continue
            for line in before:
                there = move(old, new, *line[:2]) + move(old, new, *line[2:])
                # Lines at the edge are cut off, and new ones come in.
                off.append(min((max(abs(a - b) for a, b in zip(there, other)) for other in now), default=99))
        self.assertGreater(max(rolls), 0.02)
        self.assertGreater(max(turns), 0.002)
        self.assertLess(sorted(off)[len(off) // 2], 0.1)

    def test_zoom_from_outside(self):
        """It goes on while the key is held, and weapons are parts of the aircraft."""
        key = lambda vk, down: (1, vk, down, 0)
        inputs = {10: [key(0x33, 1)], 12: [key(0x33, 0)], 30: [key(0x10, 1)], 31: [key(0x26, 1)],
                  32: [key(0x10, 0)], 37: [key(0x26, 0)]}
        far = []
        for words in self.messages(45, mission=2, inputs_at=inputs)[25:]:
            self.assertFalse(words[MARKS])
            objects = [words[at:at + 10] for at in range(len(words) - 10 * words[12], len(words), 10)]
            wholes = [objects[(o[5] >> 16) - 1] for o in objects if o[5] >> 16]
            self.assertGreater(len(wholes), 3)
            for whole in wholes:
                self.assertEqual((whole[0] >> 16 & 0xff, whole[5] >> 16), (SOLID, 0))
            far.append(min(math.hypot(*struct.unpack("<3i", struct.pack("<3I", *whole[6:9]))) for whole in wholes))
        self.assertAlmostEqual(far[0], 2500, delta=5)
        self.assertEqual(sum(a - b > 50 for a, b in zip(far, far[1:])), 6, far)
        self.assertAlmostEqual(far[-1], far[-4], delta=5)

    def test_stream(self):
        known, sent = set(), []
        for words in self.messages(12):
            colours, meshes, count = words[10:13]
            self.assertGreater(colours, 0x400)
            at = HEAD + colours
            for _ in range(meshes):
                slot, sizes, indices, exponent = words[at:at + 4]
                vertices, faces = sizes & 0xffff, sizes >> 16
                at += 4 + (3 * vertices + 1) // 2 + (3 * faces + 1) // 2
                for flags, colour in zip(words[at:at + 2 * faces:2], words[at + 1::2]):
                    self.assertFalse(flags & 2, "a hidden face")
                    self.assertLess(colour, colours)
                self.assertEqual(sum(w >> 16 for w in words[at:at + 2 * faces:2]), indices)
                at += 2 * faces + (indices + 1) // 2
                known.add(slot)
            self.assertEqual(len(words) - at, 10 * count)
            kinds = {word >> 16 for word in words[at::10]}
            self.assertLessEqual({word & 0xffff for word in words[at::10]}, known)
            self.assertEqual(len(set(words[at + 9::10])), count, "identities")
            self.assertLessEqual({TERRAIN, FLAT, SHADOW, SOLID, BILLBOARD, HILL, CANOPY}, kinds)
            self.assertEqual(words[BANDS], 3 | 1 << 16)     # low over the ground
            sent.append(meshes)
        # The world is sent once. Later messages only have what is new.
        self.assertGreater(sent[0], 20)
        self.assertLess(sum(sent[4:]), sent[0])

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_like_the_polygons(self):
        """The hangar ahead in mission 1 looks the same either way."""
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy")
            paths = [Path(directory, f"{i}.bmp") for i in range(2)]
            hosts = [subprocess.Popen(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "1", *options,
                 "--screen", "1280x960", "--max-frames", "24", "--snapshot", path],
                env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                for options, path in zip((["--opengl"], ["--new-renderer", "--cockpit-2d", "--flat-shadows"]), paths)]
            for host in hosts:
                self.assertEqual(host.wait(45), 0)
            (size, old), (new_size, new) = map(picture, paths)
        self.assertEqual(size, new_size)
        # Below the hills, which the game places at random.
        places = [(x, y) for y in range(200, 390, 5) for x in range(0, 1280, 5)]
        differ = [p for p in places
                  if max(abs(a - b) for a, b in zip(old(*p), new(*p))) > 12]
        self.assertLess(len(differ), len(places) // 50, differ[:20])

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_cockpit_in_the_window(self):
        """Our cockpit has its instruments where the game takes the mouse."""
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy")
            paths = [Path(directory, f"{i}.bmp") for i in range(2)]
            hosts = [subprocess.Popen(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "1", "--new-renderer",
                 "--screen", "1920x1080", "--max-frames", "24", "--snapshot", path, *option],
                env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                for option, path in zip((["--cockpit-2d"], ["--cockpit-3d"]), paths)]
            for host in hosts:
                self.assertEqual(host.wait(45), 0)
            (size, old), (new_size, new) = map(picture, paths)
        self.assertEqual(size, new_size)

        def differ(xs, ys):
            places = [(x, y) for y in ys for x in xs]
            return sum(max(abs(a - b) for a, b in zip(old(*p), new(*p))) > 40
                       for p in places) / len(places)
        # Instruments, in pixels of the largest art: middle and half of the size.
        # Only their marks may differ a little, the metal around them is ours.
        for x, y, half, limit in ((1021, 736, 110, 0.05), (377, 587, 60, 0.25), (229, 781, 48, 0.2),
                                  (393, 771, 52, 0.25), (803, 587, 58, 0.25), (798, 774, 58, 0.3)):
            part = differ(*(range(int(1.2414 * (i - half) + left), int(1.2414 * (i + half) + left), 3)
                            for i, left in ((x, 245), (y, 0))))
            self.assertLess(part, limit, (x, y))
        # A post of the windscreen that was sky.
        self.assertGreater(differ(range(535, 556, 2), range(15, 40, 3)), 0.8)

        # The housing of the radar screen is smooth, that of the game has grain.
        def grain(get):
            pixels = [get(x, y)[1] for x in range(816, 822) for y in range(800, 818)]
            return sum(abs(a - b) for a, b in zip(pixels, pixels[1:])) / len(pixels)
        self.assertLess(grain(new), 3)
        self.assertGreater(grain(old), 3)

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_horizon_in_the_window(self):
        """The ball has the sky and the ground where the game has them."""
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            hosts, paths = [], []
            for name, option in (("old", ["--cockpit-2d"]), ("new", ["--cockpit-3d"])):
                paths.append([Path(directory, f"{name}{i}.bmp") for i in range(3)])
                script = Path(directory, name)
                script.write_text("wait 14\nkeydown a\nwait 2\nkeyup a\nwait 2\nmove 1500 1100\n" +
                                  "".join(f"wait 9\nsnapshot {p}\n" for p in paths[-1]) + "quit\n")
                hosts.append(subprocess.Popen(
                    [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "2", "--new-renderer",
                     "--screen", "1920x1440", "--script", script, *option],
                    env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
            for host in hosts:
                self.assertEqual(host.wait(60), 0)
            pictures = [[picture(p)[1] for p in row] for row in paths]
        # Both runs may differ by a step of the game: look at the middle of
        # each quarter of the ball.
        def kinds(get):
            result = []
            for x, y in ((980, 1110), (1060, 1192), (980, 1270), (900, 1192)):
                pixels = [get(x + dx, y + dy) for dx in range(-12, 13, 4) for dy in range(-12, 13, 4)]
                blue = sum(p[2] > p[0] + 60 for p in pixels)
                result.append(blue / len(pixels))
            return result
        seen = set()
        for old, new in zip(*pictures):
            for a, b in zip(kinds(old), kinds(new)):
                if a > 0.9 or a < 0.1:
                    self.assertAlmostEqual(a, b, delta=0.3)
                    seen.add(a > 0.5)
        self.assertEqual(seen, {False, True})

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_slip_in_the_window(self):
        """The ball below the horizon goes away from the pedal that is down."""
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            hosts, paths = [], []
            # The A key ends the autopilot. The fifth byte of the input is the
            # rudder, to the left.
            for name, rudder in (("left", 0x7f), ("right", 0x81)):
                flight, script = Path(directory, f"{name}.a10replay"), Path(directory, name)
                words = [(0, 34, 1, 0, 0), (1, 32, 0, 0, 0), (16, 32, 0, 0, 0x1410000),
                         (18, 32, 0, 0, 0x410000), (40, 32, 0, rudder, 0)]
                flight.write_bytes(b"A-10 Cuba replay 1\ntitle Slip\nmission 2\nwhen 1\nsteps 200\njoystick 1\n"
                                   b"planned 0\nresult 0\nscreen 1920x1440\n"
                                   b"weapons 1,6,3,9,15,0,15,9,3,6,1,1350\n\n" +
                                   b"".join(struct.pack("<5I", *w) for w in words))
                paths.append([Path(directory, f"{name}{i}.bmp") for i in range(2)])
                script.write_text(f"wait 35\nsnapshot {paths[-1][0]}\nwait 60\nsnapshot {paths[-1][1]}\n"
                                  "wait 2\nquit\n")
                hosts.append(subprocess.Popen(
                    [HOST, "--runner", RUNNER, "--game-dir", GAME, "--replay", flight, "--new-renderer",
                     "--cockpit-3d", "--screen", "1920x1440", "--script", script],
                    env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
            for host in hosts:
                self.assertEqual(host.wait(60), 0)

            def ball(path):
                """How far it is to the right of the middle of its tube."""
                get = picture(path)[1]
                dark = [x for x in range(930, 1032) if max(get(x, 1395)) < 75]
                self.assertGreater(len(dark), 12)
                return sum(dark) / len(dark) - 981
            (before, left), (also_before, right) = [[ball(p) for p in row] for row in paths]
        self.assertAlmostEqual(before, 0, delta=6)
        self.assertAlmostEqual(also_before, 0, delta=6)
        self.assertGreater(left, 12)
        self.assertLess(right, -12)

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_low_head(self):
        """The canopy of the game's A-10 is in the way of the eyes there."""
        with tempfile.TemporaryDirectory() as directory:
            path, script = Path(directory, "eyes.bmp"), Path(directory, "script")
            script.write_text(f"wait 20\nsnapshot {path}\nquit\n")
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            self.assertEqual(subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "2", "--new-renderer",
                 "--vr-sim", "-20,5,0,700x700@0,-20,0", "--screen", "1400x700", "--script", script],
                env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60).returncode, 0)
            get = picture(path)[1]
        # Between the dashboard and the canopy's frame there is only sky.
        for x, y in ((620, 312), (640, 310), (660, 312)):
            self.assertGreater(min(get(x, y)[1:]), 120, (x, y, get(x, y)))

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_ground_around_the_map(self):
        """Training has one piece of terrain, in a desert."""
        with tempfile.TemporaryDirectory() as directory:
            path, script = Path(directory, "map.bmp"), Path(directory, "script")
            script.write_text(f"wait 20\nkey Escape\nwait 10\nsnapshot {path}\nwait 2\nquit\n")
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            self.assertEqual(subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "1", "--new-renderer",
                 "--screen", "960x600", "--script", script],
                env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60).returncode, 0)
            get = picture(path)[1]
        self.assertEqual(get(6, 6), (0x9e, 0x9e, 0x70))

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_throttles_in_the_headset(self):
        """They go forward and back with the keys of the game."""
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            paths = [Path(directory, f"{i}.bmp") for i in range(3)]
            script = Path(directory, "script")
            script.write_text("wait 14\nkeydown a\nwait 2\nkeyup a\nwait 12\n"
                              f"snapshot {paths[0]}\nkeydown =\nwait 40\nkeyup =\nsnapshot {paths[1]}\n"
                              f"keydown -\nwait 60\nkeyup -\nsnapshot {paths[2]}\nquit\n")
            self.assertEqual(subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "2", "--new-renderer",
                 "--vr-sim", "-20,-48,0,700x700", "--screen", "1400x700", "--script", script],
                env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60).returncode, 0)
            pictures = [picture(path)[1] for path in paths]

        # The light levers stand at the front of their dark slots only when
        # the throttles are open.
        front = [sum(min(get(x, y)) > 90 for y in range(315, 338) for x in range(240, 278))
                 for get in pictures]
        self.assertLess(front[0], 10, front)
        self.assertGreater(front[1], 60, front)
        self.assertLess(front[2], 10, front)

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_lamps_in_the_window(self):
        """Autopilot, gear and the pages of the small screen follow their keys."""
        def lit(path, x, y, w, h):
            """The mean colour of a lamp. Places are those of the largest art."""
            _, get = picture(path)
            at = [get(196 + i, j) for i in range(x, x + w) for j in range(y, y + h)]
            return [sum(p[k] for p in at) / len(at) for k in range(3)]
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            paths = [Path(directory, f"{i}.bmp") for i in range(2)]
            script = Path(directory, "script")
            keys = "".join(f"keydown {k}\nwait 2\nkeyup {k}\nwait 4\n" for k in ("a", "Keypad -", "g"))
            script.write_text(f"wait 14\nsnapshot {paths[0]}\n{keys}snapshot {paths[1]}\nquit\n")
            self.assertEqual(subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "2", "--new-renderer",
                 "--cockpit-3d", "--screen", "1544x870", "--script", script],
                env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60).returncode, 0)
            autopilot = [lit(path, 930, 532, 62, 4) for path in paths]
            damage = [lit(path, 586, 590, 12, 2) for path in paths]
            gear = [lit(path, 46, 746, 4, 10) for path in paths]
            television = [lit(path, 628, 590, 12, 2) for path in paths]
        self.assertLess(gear[0][0], 90, gear)
        self.assertGreater(gear[1][0], 180, gear)   # red while it moves
        self.assertGreater(autopilot[0][1], 180, autopilot)
        self.assertLess(autopilot[1][1], 80, autopilot)
        self.assertLess(damage[0][0], 90, damage)
        self.assertGreater(damage[1][0], 180, damage)
        self.assertGreater(television[0][0], 180, television)
        self.assertLess(television[1][0], 90, television)

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_small_screen_is_not_on_the_glass(self):
        """The list of damages shows on its screen only, not on the glass of the HUD."""
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            paths = [Path(directory, f"{i}.bmp") for i in range(2)]
            script = Path(directory, "script")
            script.write_text(f"wait 20\nsnapshot {paths[0]}\nkeydown Keypad -\nwait 2\nkeyup Keypad -\n"
                              f"wait 6\nsnapshot {paths[1]}\nquit\n")
            self.assertEqual(subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "1", "--new-renderer",
                 "--cockpit-3d", "--screen", "1544x870", "--script", script],
                env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60).returncode, 0)
            pictures = [picture(path)[1] for path in paths]
        def green(get, columns, rows):
            return sum(g > max(r, b) + 2 for x in columns for y in rows for r, g, b in [get(x, y)])
        # Places of the largest art, which begins at column 196. Grey ground is behind the glass.
        letters = [green(get, range(196 + 930, 196 + 1110), range(640, 840)) for get in pictures]
        self.assertGreater(letters[1], 1000)
        self.assertEqual([green(get, range(196 + 420, 196 + 735), range(260, 355)) for get in pictures], [0, 0])

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_radar_in_the_window(self):
        """The test of the radar warner has lines on its screen, in both cockpits."""
        def lines(path):
            """Where the green pixels of the screen are, from its middle."""
            _, get = picture(path)
            places = [(x, y) for x in range(-80, 81) for y in range(-80, 81) if x * x + y * y < 6400]
            return [(x, y) for x, y in places
                    for r, g, b in [get(196 + 377 + x, 587 + y)] if g > 75 and g > 1.7 * r and g > 1.7 * b]
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            runs, paths = [], []
            for cockpit in (["--cockpit-3d"], ["--cockpit-2d"]):
                shots = [Path(directory, f"{cockpit[0]}{i}.bmp") for i in range(3)]
                script = Path(directory, f"script{cockpit[0]}")
                click = "button down\nwait 3\nbutton up\n"
                script.write_text(f"wait 14\nsnapshot {shots[0]}\nkeydown Left Ctrl\nwait 6\nmove 747 529\nwait 6\n"
                                  f"{click}wait 60\nsnapshot {shots[1]}\n"
                                  f"move 706 529\nwait 6\n{click}wait 6\nsnapshot {shots[2]}\nquit\n")
                runs.append(subprocess.Popen(
                    [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "2", "--new-renderer",
                     *cockpit, "--screen", "1544x870", "--script", script],
                    env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
                paths.append(shots)
            self.assertEqual([run.wait(timeout=60) for run in runs], [0, 0])
            ours, theirs = ([lines(path) for path in shots] for shots in paths)
        for before, during, off in (ours, theirs):
            self.assertEqual((before, off), ([], []))
            self.assertGreater(len(during), 60)
            # Two times three that turn against each other, all around.
            self.assertGreaterEqual(len({(x > 0, y > 0) for x, y in during if x * x + y * y > 100}), 3)
        far = [max(x * x + y * y for x, y in during) ** .5 for _, during, _ in (ours, theirs)]
        self.assertAlmostEqual(*far, delta=8)

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_hud_modes_and_compass(self):
        """The HUD has parts at the end of the game's memory; the tape shows the heading."""
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            hosts, paths = [], {}
            for mission in (2, 9):
                paths[mission] = Path(directory, f"{mission}.bmp")
                script = Path(directory, f"script{mission}")
                script.write_text("wait 14\n" + "keydown 0\nwait 2\nkeyup 0\nwait 6\n" * 3 +
                                  f"snapshot {paths[mission]}\nwait 2\nquit\n")
                hosts.append(subprocess.Popen(
                    [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", str(mission), "--new-renderer",
                     "--cockpit-3d", "--screen", "1544x870", "--script", script],
                    env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
            self.assertEqual([host.wait(timeout=60) for host in hosts], [0, 0])
            get = {mission: picture(path)[1] for mission, path in paths.items()}
        # Only the marks of numbers reach this row. The middle of the drum shows
        # 45 degrees, between the 6 and the 3, or 90, which has a number.
        def marks(mission):
            return [x - 1028 for x in range(1004, 1053) if sum(get[mission](x, 77)) < 450]
        self.assertTrue(marks(2) and all(9 < abs(x) < 17 for x in marks(2)), marks(2))
        self.assertTrue(marks(9) and all(abs(x) < 3 for x in marks(9)), marks(9))

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_colours_of_the_panel(self):
        """Our panel has the light of the game's by day and at night, when only lamps stay bright."""
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            hosts, paths = [], {}
            for mission in (2, 12):
                for option in ("--polygons", "--cockpit-3d"):
                    path = paths[mission, option] = Path(directory, f"{mission}{option}.bmp")
                    more = [option] if option == "--cockpit-3d" else []
                    hosts.append(subprocess.Popen(
                        [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", str(mission),
                         "--new-renderer", "--screen", "1544x870", "--max-frames", "24",
                         "--snapshot", path, *more],
                        env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
            self.assertEqual([host.wait(timeout=60) for host in hosts], [0] * 4)
            get = {key: picture(path)[1] for key, path in paths.items()}

        def mean(key, x, y):
            at = [get[key](196 + x + i, y + j) for i in range(-3, 4) for j in range(-3, 4)]
            return [sum(p[k] for p in at) / len(at) for k in range(3)]
        # Dials for speed, time, climb and height, the panel, the screen, a red button.
        for mission in (2, 12):
            for x, y in ((370, 745), (215, 765), (770, 575), (770, 755), (230, 490), (560, 470), (1000, 700),
                         (265, 424)):
                old, new = mean((mission, "--polygons"), x, y), mean((mission, "--cockpit-3d"), x, y)
                self.assertLess(max(abs(a - b) for a, b in zip(old, new)), 12, (mission, x, y, old, new))
        # The lamp of the SAS, and white paint.
        self.assertGreater(mean((12, "--cockpit-3d"), 1020, 532)[1], 180)
        self.assertLess(max(mean((12, "--cockpit-3d"), 581, 419)), 130)

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_all_views(self):
        """Every view can be chosen, also those from outside, which have no cockpit."""
        with tempfile.TemporaryDirectory() as directory:
            hosts, shots = [], []
            for i, options in enumerate((["--cockpit-3d"], ["--vr-sim", "0,0,0,640x640"])):
                env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                           XDG_CONFIG_HOME=str(Path(directory, f"config{i}")))
                paths = [Path(directory, f"{i}-{key}.bmp") for key in "34567890"]
                script = Path(directory, f"script{i}")
                script.write_text("wait 16\n" + "".join(
                    f"keydown {key}\nwait 2\nkeyup {key}\nwait 5\n" + f"snapshot {path}\nwait 1\n"
                    for key, path in zip("34567890", paths)) + "keydown 1\nwait 2\nkeyup 1\nwait 5\nquit\n")
                shots.append(paths)
                hosts.append(subprocess.Popen(
                    [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "2", "--new-renderer",
                     "--screen", "800x600", "--script", script, *options],
                    env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
            self.assertEqual([host.wait(timeout=60) for host in hosts], [0] * 2)
            for paths in shots:
                # Behind the aircraft, beside it, and in the tower.
                self.assertEqual(len({paths[i].read_bytes() for i in (0, 1, 3)}), 3)

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_other_cockpit_in_the_headset(self):
        """The flat panel, whose picture the 3D cockpit does without, is there at once under the menu."""
        def press(*keys):
            return "".join(f"keydown {key}\nwait 2\nkeyup {key}\nwait 2\n" for key in keys)
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            paths = [Path(directory, f"{i}.bmp") for i in range(3)]
            script = Path(directory, "script")
            script.write_text("wait 20\n" + press("pause", *["down"] * 7, "return", "down", "down") +
                              "".join(f"wait 25\nsnapshot {path}\n" + press("right") for path in paths) + "quit\n")
            self.assertEqual(subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "2", "--new-renderer",
                 "--vr-sim", "0,-15,0,700x700", "--screen", "1400x700", "--script", script],
                env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60).returncode, 0)
            pictures = [picture(path)[1] for path in paths]
        # The yellow stripes between the menu and its left panel, and the side of our cockpit.
        for i, get in enumerate(pictures):
            yellow = sum(p[0] > 150 and p[1] > 150 and p[2] < 80
                         for p in (get(x, y) for x in range(356, 376) for y in range(295, 345)))
            self.assertGreater(yellow, 20, i)
        ours, flat, again = (get(80, 600) for get in pictures)
        self.assertGreater(max(abs(a - b) for a, b in zip(ours, flat)), 10)
        # The light of the sun may have moved on.
        self.assertLess(max(abs(a - b) for a, b in zip(ours, again)), 4)

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_window_beside_the_headset(self):
        """The window gets the game's panel at once when it no longer shows the headset's picture."""
        def press(*keys):
            return "".join(f"keydown {key}\nwait 2\nkeyup {key}\nwait 2\n" for key in keys)
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            paths = [Path(directory, f"{i}.bmp") for i in range(2)]
            script = Path(directory, "script")
            script.write_text("wait 20\n" + press("pause", *["down"] * 7, "return", "down", *["left"] * 3) +
                              f"wait 20\nsnapshot {paths[0]}\n" + press("pause") +
                              f"wait 6\nsnapshot {paths[1]}\nwait 1\nquit\n")
            self.assertEqual(subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "2", "--new-renderer",
                 "--vr-sim", "0,-15,0,700x700", "--screen", "1200x700", "--script", script],
                env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60).returncode, 0)
            pictures = [picture(path)[1] for path in paths]
        # The blue and brown ball, below the menu, which has no panels in so small a window.
        for i, get in enumerate(pictures):
            self.assertGreater(get(590, 565)[2], 200, i)
            self.assertLess(get(590, 630)[2], 80, i)

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_infrared_screen(self):
        """What an infrared Maverick sees is as in the game, on the TV and behind the glass of the HUD."""
        with tempfile.TemporaryDirectory() as directory:
            runner = Path(directory, "runner")
            runner.write_text(f'#!/bin/sh\nexec "{RUNNER.resolve()}" "$@" '
                              '--loadout 1,6,4,14,14,0,14,14,4,6,1,8000\n')
            runner.chmod(0o755)
            press = "keydown {0}\nwait 2\nkeyup {0}\nwait 4\n"
            hosts, paths = [], []
            for i, options in enumerate((["--original"], ["--new-renderer", "--cockpit-2d"], ["--new-renderer"])):
                paths.append(Path(directory, f"{i}.bmp"))
                script = Path(directory, f"script{i}")
                script.write_text("wait 20\n" + press.format("m") + press.format("F3") +
                                  f"wait 10\nsnapshot {paths[i]}\nwait 2\nquit\n")
                env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                           XDG_CONFIG_HOME=str(Path(directory, f"config{i}")))
                hosts.append(subprocess.Popen(
                    [HOST, "--runner", runner, "--game-dir", GAME, "--mission", "1", "--screen", "1544x870",
                     "--script", script, *options],
                    env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
            self.assertEqual([host.wait(timeout=60) for host in hosts], [0] * 3)
            old, *new = [picture(path)[1] for path in paths]
        # On the TV: a wall, the front of the hangar, to both sides of its edge
        # and the ground. Then the last two behind the glass, and beside that.
        for x, y in ((1140, 720), (1180, 670), (1148, 760), (1168, 760), (1250, 800), (1250, 830),
                     (800, 180), (800, 300), (1150, 180)):
            for i, get in enumerate(new):
                self.assertLess(max(abs(a - b) for a, b in zip(old(x, y), get(x, y))), 10,
                                (i, x, y, old(x, y), get(x, y)))

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_screen_goes_on_and_off(self):
        """The game forgets its screen for a Maverick when that or the view changes."""
        with tempfile.TemporaryDirectory() as directory:
            runner, script = Path(directory, "runner"), Path(directory, "script")
            runner.write_text(f'#!/bin/sh\nexec "{RUNNER.resolve()}" "$@" '
                              '--loadout 1,6,4,14,14,0,14,14,4,6,1,8000\n')
            runner.chmod(0o755)
            press = "keydown {0}\nwait 2\nkeyup {0}\nwait 4\n"
            script.write_text("wait 20\n" + "".join(
                press.format(key) for key in ["m"] + 3 * ["F3", "F12"] + ["F3", "1", "2", "3", "1"]) +
                "wait 10\nprint alive\nquit\n")
            result = subprocess.run(
                [HOST, "--runner", runner, "--game-dir", GAME, "--mission", "1", "--new-renderer",
                 "--screen", "1280x870", "--script", script],
                env=dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                         XDG_CONFIG_HOME=directory),
                capture_output=True, timeout=60)
            self.assertIn(b"alive", result.stdout, result.stderr)
            self.assertEqual(result.returncode, 0, result.stderr)

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_infrared_in_the_headset(self):
        """The glass of the flat panel has the colours of that of the cockpit in 3D."""
        with tempfile.TemporaryDirectory() as directory:
            runner = Path(directory, "runner")
            runner.write_text(f'#!/bin/sh\nexec "{RUNNER.resolve()}" "$@" '
                              '--loadout 1,6,4,14,14,0,14,14,4,6,1,8000\n')
            runner.chmod(0o755)
            press = "keydown {0}\nwait 2\nkeyup {0}\nwait 4\n"
            hosts, paths = [], []
            for i in range(2):
                config = Path(directory, f"config{i}")
                Path(config, "a10cuba").mkdir(parents=True)
                Path(config, "a10cuba", "config").write_text(f"vr-cockpit = {i}\n")
                paths.append(Path(directory, f"{i}.bmp"))
                script = Path(directory, f"script{i}")
                script.write_text("wait 20\n" + press.format("m") + press.format("F3") +
                                  f"wait 10\nsnapshot {paths[i]}\nwait 2\nquit\n")
                env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                           XDG_CONFIG_HOME=str(config))
                hosts.append(subprocess.Popen(
                    [HOST, "--runner", runner, "--game-dir", GAME, "--mission", "2", "--new-renderer",
                     "--vr-sim", "0,-5,0,800x800", "--screen", "1600x800", "--script", script],
                    env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
            self.assertEqual([host.wait(timeout=60) for host in hosts], [0] * 2)
            pictures = [picture(path)[1] for path in paths]
        # The rail beside the seat is only in one of them.
        self.assertNotEqual(pictures[0](60, 620), pictures[1](60, 620))
        # The sky from below the top of the glass to above the horizon, and beside it.
        for x, y in ((385, 330), (420, 330), (450, 340), (385, 360), (450, 360)):
            flat, solid = (get(x, y) for get in pictures)
            self.assertLess(max(abs(a - b) for a, b in zip(flat, solid)), 6, (x, y, flat, solid))
            self.assertGreater(flat[0], flat[2], (x, y, flat))
        self.assertLess(pictures[0](420, 290)[0], pictures[0](420, 290)[2])

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_levers_in_the_window(self):
        """The 3D levers follow the master arm and the gun rate."""
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            paths = [Path(directory, f"{i}.bmp") for i in range(3)]
            press = "keydown {0}\nwait 2\nkeyup {0}\nwait 10\n"
            script = Path(directory, "script")
            script.write_text("wait 14\n" + press.format("2") + f"snapshot {paths[0]}\nwait 2\n" +
                              press.format("m") + f"snapshot {paths[1]}\nwait 2\n" +
                              press.format("c") + f"snapshot {paths[2]}\nwait 2\nquit\n")
            self.assertEqual(subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "2", "--new-renderer",
                 "--cockpit-3d", "--screen", "1920x1440", "--script", script],
                env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60).returncode, 0)
            pictures = [picture(path)[1] for path in paths]

        # The counter has 1350 rounds. A little above the middle a 1 has a
        # stroke in the middle, a 3 at the right, a 5 at the left, a 0 at both.
        digits = []
        for middle in (580, 603, 626, 648):
            strokes = [min(pictures[0](x, 957)) > 190 for x in range(middle - 10, middle + 11)]
            digits.append((any(strokes[:7]), any(strokes[8:13]), any(strokes[14:])))
        self.assertEqual(digits, [(False, True, False), (False, False, True),
                                  (True, False, False), (True, False, True)])

        def changed(first, xs):
            places = [(x, y) for y in range(960, 1040, 2) for x in xs]
            return sum(max(abs(a - b) for a, b in zip(pictures[first](*p), pictures[first + 1](*p))) > 40
                       for p in places)
        master, rate = range(80, 160, 2), range(700, 770, 2)
        self.assertGreater(changed(0, master), 60)
        self.assertLess(changed(0, rate), 5)
        self.assertGreater(changed(1, rate), 60)
        self.assertLess(changed(1, master), 5)

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_instruments_at_night(self):
        """They stay as they are while the game gives its colours other numbers."""
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            paths = [Path(directory, f"{i}.bmp") for i in range(2)]
            script = Path(directory, "script")
            script.write_text("wait 12\n" + "".join(
                "keydown n\nwait 1\nkeyup n\nwait 1\n" * keys + f"wait 4\nsnapshot {path}\n"
                for keys, path in zip((0, 28), paths)) + "quit\n")
            self.assertEqual(subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "9", "--new-renderer",
                 "--vr-sim", "0,-15,0,900x900", "--screen", "1800x900", "--script", script],
                env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60).returncode, 0)
            pictures = [picture(path)[1] for path in paths]
        light = []
        for get in pictures:
            # The climb indicator has light marks on a dark face.
            dial = [sum(get(x, y)) / 3 for x in range(515, 570, 2) for y in range(435, 490, 2)]
            mean = sum(dial) / len(dial)
            light.append(mean)
            self.assertGreater(sum(v > 1.25 * mean for v in dial), 20, dial)
        self.assertLess(light[1], light[0] / 2)
        # A post of the display is grey in the dark, not red or yellow.
        post = [pictures[1](x, y) for x in range(392, 400) for y in range(290, 380, 5)]
        self.assertLess(max(max(p) - min(p) for p in post), 25, post)

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_other_renderer_in_the_headset(self):
        """The game draws the eyes again as soon as the scene is switched off."""
        with tempfile.TemporaryDirectory() as directory:
            env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy",
                       XDG_CONFIG_HOME=directory)
            paths = [Path(directory, f"{i}.bmp") for i in range(3)]
            graphics = "key Pause\n" + 4 * "key Down\n" + "key Return\nkey Down\n"
            script = Path(directory, "script")
            script.write_text(
                f"wait 14\nsnapshot {paths[0]}\n"
                f"{graphics}key Left\nkey Pause\nwait 10\nsnapshot {paths[1]}\n"
                f"{graphics}key Right\nkey Pause\nwait 10\nsnapshot {paths[2]}\nquit\n")
            result = subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "2", "--new-renderer",
                 "--vr-sim", "0,-10,0,900x900", "--screen", "1800x900", "--script", script],
                env=env, capture_output=True, timeout=60)
            self.assertEqual(result.returncode, 0, result.stderr)
            pictures = [picture(path)[1] for path in paths]
        kinds = [line.rsplit(b"(", 1)[1] for line in result.stderr.splitlines()
                 if line.startswith(b"VR eye 0:")]
        self.assertEqual(kinds[-3:], [b"scene)", b"OpenGL polygons)", b"scene)"])
        # Only ours has grey side panels, the game's cockpit is brown and green.
        for get, ours in zip(pictures, (True, False, True)):
            floor = [get(x, y) for x in range(420, 480, 6) for y in range(720, 760, 6)]
            grey = sum(max(p) - min(p) < 15 for p in floor)
            self.assertEqual(grey > len(floor) / 2, ours, floor)


if __name__ == "__main__":
    if "--frame-fd" in sys.argv:
        send_frames()
    else:
        sys.exit(check(sys.argv[1]))
