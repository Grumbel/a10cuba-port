#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later

"""Check desktop GL composition with synthetic frames and an optional live flight."""

import os
from pathlib import Path
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

# Somebody may touch a real gamepad while the tests run.
os.environ["SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT"] = "0x0001/0x0001"


def send_frames():
    assert '--opengl' in sys.argv
    fd = int(sys.argv[sys.argv.index('--frame-fd') + 1])
    width, height = 320, 240
    palette = bytearray(1024)
    for index, rgb in [(1, (0, 0, 255)), (2, (0, 255, 0)),
                       (3, (255, 0, 0)), (131, (255, 255, 0)),
                       (4, (255, 80, 40)), (132, (180, 60, 10))]:
        palette[4 * index:4 * index + 3] = bytes(rgb)
    pixels = bytes([1]) * width * height
    # Principal point (160,120), focal length 160 pixels, near plane z=16.
    lighting = os.environ['A10_TEST_LIGHT']
    darkness = {'day': 0, 'dusk': 96, 'night': 192}[lighting]
    stream = bytearray(struct.pack('<hhhhHH', -640, -480, 40, -40, 16, darkness))

    def face(priority, colour, *points):
        stream.extend(struct.pack('<BBH', len(points), colour, priority))
        for x, y in points:
            stream.extend(struct.pack('<hh', x, y))

    def camera(priority, colour, *points, exponent=0, ground=None):
        marker = 0x100 if ground else 0
        stream.extend(struct.pack('<HhBBh', marker, exponent, len(points), colour, priority))
        if ground:
            stream.extend(struct.pack('<i3hxx', *ground))
        for point in points:
            stream.extend(struct.pack('<iii', *point))

    # Red L in front of a green rectangle submitted later. Coordinates
    # are in quarter pixels. A half-pixel edge tests output resolution.
    face(12000, 3, (80, 80), (960, 80), (960, 320), (400, 320),
         (400, 640), (80, 640))
    # Left edge behind the near plane. The clipped edge projects to
    # x=130. A screen-space approximation would reach x=40.
    camera(6, 3, (-6, -2, 8), (0, -2, 24), (0, -6, 24), (-6, -6, 8))
    # A distant sloping face spans x=220..300. Its right edge is twice
    # as far away, so the projected height halves from 80 to 40.
    camera(7, 3, (60000, 40000, 160000), (280000, 40000, 320000),
           (280000, -40000, 320000), (60000, -40000, 160000))
    # One distant red strip in two model scales. Both halves must
    # receive the same haze at equal distances from the optical axis.
    camera(8, 3, (-128000, -60000, 160000), (0, -60000, 160000),
           (0, -100000, 160000), (-128000, -100000, 160000))
    camera(8, 3, (0, -3750, 10000), (8000, -3750, 10000),
           (8000, -6250, 10000), (0, -6250, 10000), exponent=4)
    # The same raw depth as the left half, but close to the eye.
    camera(9, 3, (0, -60000, 160000), (20000, -60000, 160000),
           (20000, -100000, 160000), (0, -100000, 160000), exponent=-5)
    # A close backdrop representing level ground below the camera.
    camera(10, 3, (20, 0, 160), (50, 0, 160), (50, -50, 160), (20, -50, 160),
           ground=(3000, 0, 16384, 0))
    face(5, 2, (0, 0), (1120, 0), (1120, 960), (0, 960))
    camera(-1, 1, (-16, 12, 16), (16, 12, 16), (16, -12, 16), (-16, -12, 16))
    if lighting == 'dusk':
        # Full viewport sky at priority 1, behind the green rectangle.
        stream.extend(struct.pack('<BBh', 1, 4, 1))
    mask = bytearray(width * height)
    for y in range(height):
        for x, layer in [(40, 1), (80, 2), (120, 3)]:
            mask[y * width + x:y * width + x + 10] = bytes([layer]) * 10

    with os.fdopen(fd, 'wb') as pipe:
        # Startup uses a normal indexed frame and SDL's own context.
        for tag in (0xa10f0001, 0xa10f0005):
            pipe.write(struct.pack('<III', tag, width, height))
            pipe.write(palette)
            pipe.write(pixels)
        pipe.write(struct.pack('<II', len(stream) // 4, 128))
        pipe.write(stream)
        pipe.write(mask)


def check(host):
    with tempfile.TemporaryDirectory() as tmp:
        # The host passes the EXE path as argv[1] to the supplied runner.
        # Have Python execute the synthetic producer above.
        Path(tmp, 'A10Cuba.exe').write_bytes(Path(__file__).read_bytes())
        path = Path(tmp, 'flight.bmp')
        args = [host, '--game-dir', tmp, '--runner', sys.executable, '--no-qemu',
                '--opengl', '--screen', '640x480', '--max-frames', '2', '--snapshot', path]
        env = dict(os.environ, SDL_VIDEO_DRIVER='offscreen', SDL_AUDIO_DRIVER='dummy',
                   A10_TEST_LIGHT='day')
        for incompatible in (['--stereo'], ['--eye-offset', '0'], ['--vr', '--stereo']):
            result = subprocess.run(args + incompatible, env=env, timeout=10)
            assert result.returncode == 2
        result = subprocess.run(args, env=env, capture_output=True, timeout=15)
        if b'OpenGL flight startup:' in result.stderr and any(
                msg in result.stderr for msg in (b'not available', b'not supported',
                                                 b'Could not create GL context')):
            print(result.stderr.decode())
            return 77
        assert result.returncode == 0, result.stderr
        bmp = path.read_bytes()
        env['A10_TEST_LIGHT'] = 'night'
        subprocess.run(args, env=env, check=True, timeout=15)
        night = path.read_bytes()
        env['A10_TEST_LIGHT'] = 'dusk'
        subprocess.run(args, env=env, check=True, timeout=15)
        dusk = path.read_bytes()

    start, = struct.unpack_from('<I', bmp, 10)
    w, h, _, bits = struct.unpack_from('<iiHH', bmp, 18)
    assert (w, abs(h), bits) == (640, 480, 32)

    def pixel(x, y, expected=None, *, frame=bmp):
        row = h - 1 - y if h > 0 else y
        offset = start + 4 * (row * w + x)
        actual = tuple(frame[offset:offset + 3][::-1])
        if expected is not None:
            assert actual == expected, (x, y, expected, actual)
        return actual

    red, green, blue = (255, 0, 0), (0, 255, 0), (0, 0, 255)
    pixel(60, 60, red)
    pixel(60, 200, red)
    pixel(300, 200, green)  # concave cutout
    pixel(90, 60, blue)  # panel
    pixel(170, 60, (255, 255, 0))  # glass over red
    pixel(250, 60, blue)  # symbology
    pixel(600, 60, blue)  # uncovered
    pixel(478, 60, red)
    pixel(479, 60, green)
    pixel(230, 300, green)  # clipped away
    pixel(270, 300, red)  # survives near clipping and wins over the screen layer
    pixel(540, 180, green)  # foreshortening
    # Haze increases across a single sloping polygon.
    near, far = pixel(450, 180), pixel(580, 240)
    assert 255 > near[0] > far[0] > 0, (near, far)
    assert far[2] > near[2] > near[1] > 0, (near, far)
    # Night dims the blue contribution to a quarter of full daylight.
    dark = pixel(580, 240, frame=night)
    assert abs(dark[2] * 4 - far[2]) <= 3, (dark, far)
    pixel(270, 300, red, frame=night)
    # The flat sky covers the top and right edges at double resolution.
    # Its palette colour already includes the current lighting.
    for x, y in [(0, 0), (639, 0), (639, 479)]:
        pixel(x, y, (255, 80, 40), frame=dusk)
    pixel(300, 200, green, frame=dusk)
    pixel(90, 400, blue, frame=dusk)
    pixel(270, 300, red, frame=dusk)
    sunset = pixel(580, 240, frame=dusk)
    assert sunset[0] == 255 and abs(sunset[2] * 2 - sunset[1]) <= 1 and sunset[2] > 0, sunset
    tinted = pixel(170, 400, frame=dusk)
    assert 180 < tinted[0] < 255 and 0 < tinted[2] < 10, tinted
    # The ground recedes towards the horizon even at constant vertex z.
    assert pixel(400, 242)[2] > pixel(400, 260)[2] > 0
    pixel(400, 335, red)
    left = pixel(260, 400)
    assert left[0] > left[2] > left[1] > 0, left
    pixel(377, 400, left)
    pixel(330, 400, red)
    pixel(90, 400, blue)  # panel over distant scenery
    pixel(250, 400, blue)  # symbology over distant scenery
    glass = pixel(170, 400)
    assert 255 > glass[1] > glass[0] > glass[2] > 0, glass  # haze over yellow
    return 0


ROOT = Path(__file__).resolve().parents[1]
GAME = Path(os.environ.get("A10_CUBA_DATA_DIR", ROOT / "data/disc/A-10Cuba"))
RUNNER = Path(os.environ.get("A10_PE32_RUNNER", ROOT / "build/a10-pe32-native"))
HOST = ROOT / "build/a10-sdl-host"


@unittest.skipUnless(RUNNER.is_file() and shutil.which("qemu-i386")
                     and (GAME / "A10Cuba.exe").is_file() and (GAME / "A10Sim.dll").is_file(),
                     "requires i386 runner, qemu-i386 and game files")
class FlightTests(unittest.TestCase):

    def cockpit(self, *sizes, clock_steps=0):
        read_fd, write_fd = os.pipe()
        keys, send = os.pipe2(os.O_NONBLOCK)
        with (os.fdopen(read_fd, 'rb') as frames, os.fdopen(write_fd, 'wb') as output,
              os.fdopen(keys, 'rb') as inputs, os.fdopen(send, 'wb', buffering=0) as events):
            options = ["--resizable"] if sizes else []
            with subprocess.Popen(
                    ["qemu-i386", RUNNER, GAME / "A10Cuba.exe", GAME / "A10Sim.dll",
                     "--run-entry", "--auto-accept", "--mission", "1", "--screen", "640x480",
                     "--opengl", "--frame-fd", str(write_fd), "--input-fd", "0", *options],
                    pass_fds=(write_fd,),
                    stdin=inputs, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as game:
                output.close()
                results = []
                expected = 640
                key_frames = 0
                try:
                    for _ in range(40 + 4 * clock_steps):
                        tag, w, h = struct.unpack('<III', frames.read(12))
                        if tag == 0xa10f0002:
                            events.write(struct.pack('<4I', 7, w, 0, 0))
                            continue
                        if tag == 0xa10f0003:  # cursor
                            if w == 2:
                                rows, _, _ = struct.unpack('<III', frames.read(12))
                                frames.read(h * rows * 4)
                            continue
                        self.assertIn(tag, (0xa10f0001, 0xa10f0005))
                        frames.read(1024)
                        pixels = frames.read(w * h)
                        if tag != 0xa10f0005:
                            self.assertFalse(results, "lost GL during flight")
                            continue
                        words, tint = struct.unpack('<II', frames.read(8))
                        stream = frames.read(4 * words)
                        mask = frames.read(w * h)
                        # Allow initial panel setup and old frames in transit.
                        if w != expected or (not results and 2 not in mask):
                            continue
                        if key_frames:
                            if key_frames == 2:
                                events.write(struct.pack('<4I', 1, ord('N'), 0, 0))
                            key_frames -= 1
                            continue
                        results.append((w, h, pixels, mask, stream, tint))
                        if len(results) <= len(sizes):
                            width, height, expected = sizes[len(results) - 1]
                            events.write(struct.pack('<4I', 8, width, height, 0))
                        elif len(results) <= len(sizes) + clock_steps:
                            events.write(struct.pack('<4I', 1, ord('N'), 1, 0))
                            key_frames = 3  # two frames down, two up
                        else:
                            return results
                    self.fail(f"no OpenGL cockpit at width {expected}")
                finally:
                    game.terminate()

    def test_resize_in_flight(self):
        frames = self.cockpit((1920, 1080, 856), (2000, 900, 1072), (700, 900, 640))
        for w, h, pixels, mask, stream, _ in frames:
            self.assertEqual(h, 480)
            self.assertEqual(struct.unpack_from('<hhhhI', stream), (-2*w, -424, 188, -188, 16))
            # The first frame at every new width retains both the glass
            # and the persistent instrument pixels at the same offsets.
            self.assertEqual(mask.count(2), frames[0][3].count(2))
            self.assertEqual(mask.count(1), frames[0][3].count(1))
            self.assertGreater(len(set(pixels)), 15)
            margin = (w - 640) // 2
            for y in (70, 235, 380):
                start = y*w + margin
                self.assertEqual(mask[start:start+640], frames[0][3][y*640:(y+1)*640])
                if margin:
                    self.assertEqual(mask[y*w], 0)
                    self.assertEqual(mask[y*w+w-1], 0)

    def test_camera_stream(self):
        (w, h, pixels, mask, stream, tint), = self.cockpit()
        # Software draws the instruments over a single flat backdrop.
        # Only the glass bit should distinguish its two exposed regions.
        self.assertEqual(len(mask), w * h)
        layers = [set() for _ in range(4)]
        for layer, pixel in zip(mask, pixels):
            layers[layer].add(pixel)
        world, panel, glass, overlay = layers
        self.assertEqual(len(world), 1)
        self.assertGreater(len(panel), 15)
        # The primary surface's untouched black border isn't HUD ink.
        self.assertNotIn(0, overlay)
        self.assertEqual(mask[0], mask[w - 1])
        self.assertNotEqual(world, glass)
        self.assertEqual(glass, {pixel | tint for pixel in world})

        # Off-centre cockpit projection, before the game rounds depth.
        self.assertEqual(struct.unpack_from('<hhhhI', stream), (-1280, -424, 188, -188, 16))
        skies, ground, exponents, depths = self.parse_stream(stream)
        self.assertFalse(skies)
        self.assertTrue(ground)
        height, _, up, _ = ground[0]
        self.assertGreater(height, 0)
        self.assertGreater(up, 16000)  # level on the tarmac
        self.assertLess(min(exponents), 0)
        self.assertGreater(max(exponents), 0)
        self.assertLess(min(depths), 0)  # includes vertices behind the eye
        self.assertGreater(max(depths), 65535)  # distant terrain needs wide coordinates

    def test_pause(self):
        read_fd, write_fd = os.pipe()
        keys, send = os.pipe2(os.O_NONBLOCK)
        with (os.fdopen(read_fd, "rb", buffering=0) as frames,
              os.fdopen(write_fd, "wb") as output, os.fdopen(keys, "rb") as inputs,
              os.fdopen(send, "wb", buffering=0) as events):
            game = subprocess.Popen(
                ["qemu-i386", RUNNER, GAME / "A10Cuba.exe", GAME / "A10Sim.dll",
                 "--run-entry", "--auto-accept", "--mission", "1", "--screen",
                 "640x480", "--opengl", "--resizable", "--frame-fd",
                 str(write_fd), "--input-fd", "0"], pass_fds=(write_fd,),
                stdin=inputs, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            output.close()

            def read(size):
                data = b""
                while len(data) < size:
                    part = frames.read(size - len(data))
                    self.assertTrue(part, "the runner has ended")
                    data += part
                return data

            def collect(count, seconds):
                """Tags of up to COUNT frames that begin within SECONDS."""
                tags = []
                while len(tags) < count and select.select([frames], [], [], seconds)[0]:
                    tag, w, h = struct.unpack("<III", read(12))
                    if tag == 0xa10f0002:
                        events.write(struct.pack("<4I", 7, w, 0, 0))
                    elif tag == 0xa10f0003:
                        if w == 2:
                            read(h * struct.unpack("<III", read(12))[0] * 4)
                    else:
                        read(1024 + w * h)
                        if tag == 0xa10f0005:
                            read(4 * struct.unpack("<II", read(8))[0] + w * h)
                        tags.append(tag)
                return tags

            def option(name, value):
                events.write(struct.pack("<4I", 9, name, value, 0))

            pause, polygons = 1, 2
            try:
                self.assertIn(0xa10f0005, collect(30, 10))
                option(pause, 1)
                self.assertLess(len(collect(10, 0.7)), 4)
                option(polygons, 0)     # noticed by the next frame only
                self.assertEqual(collect(10, 0.5), [])
                option(pause, 2)
                self.assertEqual(collect(10, 0.7), [0xa10f0001])
                option(polygons, 1)
                option(pause, 2)
                self.assertEqual(collect(10, 0.7), [0xa10f0005])
                option(pause, 0)
                self.assertEqual(len(collect(10, 5)), 10)
                # A paused game does not outlive its host.
                option(pause, 1)
                collect(10, 0.7)
                events.close()
                self.assertEqual(game.wait(5), 0)
            finally:
                game.kill()
                game.wait()

    def parse_stream(self, stream):
        offset = 12
        skies = []
        depths = []
        exponents = set()
        ground = []
        while offset < len(stream):
            camera = stream[offset] == 0
            if camera:
                marker, exponent = struct.unpack_from('<Hh', stream, offset)
                self.assertIn(marker, (0, 0x100))
                if marker == 0:
                    exponents.add(exponent)
                offset += 4
            count, _, priority = struct.unpack_from('<BBh', stream, offset)
            offset += 4
            if not camera and count == 1:
                skies.append(priority)
                continue
            self.assertTrue(3 <= count <= 150)
            if camera:
                if marker == 0x100:
                    ground.append(struct.unpack_from('<i3h', stream, offset))
                    offset += 12
                for _ in range(count):
                    depths.append(struct.unpack_from('<iii', stream, offset)[2])
                    offset += 12
            else:
                offset += 4 * count
        self.assertEqual(offset, len(stream))
        return skies, ground, exponents, depths

    def test_clock_cycle(self):
        levels = []
        for step, (w, _, pixels, mask, stream, tint) in enumerate(self.cockpit(clock_steps=48)):
            with self.subTest(step=step):
                darkness, = struct.unpack_from('<H', stream, 10)
                levels.append(darkness)
                self.assertEqual(mask[0], 0)
                self.assertEqual(mask[w - 1], 0)
                self.assertEqual(pixels[0], pixels[w - 1])
                # Only the marker and its tinted version should be left
                # in the cockpit surface, even when the sky is flat.
                self.assertEqual(set(pixels[:w // 4]), {pixels[0]})
                self.assertEqual(pixels[mask.index(2)], pixels[0] | tint)
                skies, _, _, _ = self.parse_stream(stream)
                self.assertEqual(skies, [1] if darkness else [])
        self.assertEqual(levels[0], 0)
        self.assertEqual(levels[-1], 0)
        night = levels.index(192)
        self.assertTrue(any(0 < level < 192 for level in levels[:night]))
        self.assertTrue(any(0 < level < 192 for level in levels[night:]))

    @unittest.skipUnless(HOST.is_file(), "requires SDL host")
    def test_live_cockpit(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "cockpit.bmp"
            result = subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "1",
                 "--opengl", "--screen", "1920x1080", "--max-frames", "24", "--snapshot", path],
                env=dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy"),
                capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            data = path.read_bytes()
        start, = struct.unpack_from("<I", data, 10)
        width, height, _, bits = struct.unpack_from("<iiHH", data, 18)
        # An indexed fallback snapshot would have the 1552x870 game size.
        self.assertEqual((width, abs(height), bits), (1920, 1080, 32))

        def colours(y):
            row = height - 1 - y if height > 0 else y
            offset = start + 4 * width * row
            return {data[i:i+3] for i in range(offset, offset + 4 * width, 4)}

        # Hangar and sky above the instruments, populated panel below.
        self.assertTrue(any(b > 240 and g > 210 and r < 200 for b, g, r in colours(10)))
        self.assertGreater(len(colours(750)), 15)
        # The panel only covers the centre of a wide window. Both lower
        # corners should still show the same tarmac as beside the panel.
        def sample(x, y):
            row = height - 1 - y if height > 0 else y
            offset = start + 4 * (width * row + x)
            return data[offset:offset+3]

        for x in (100, width - 100):
            tarmac = sample(x, 550)
            self.assertGreater(min(tarmac), 30)
            self.assertEqual(sample(x, 990), tarmac)


if __name__ == '__main__':
    if '--frame-fd' in sys.argv:
        send_frames()
    else:
        sys.exit(check(sys.argv[1]))
