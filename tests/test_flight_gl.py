#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later

"""Check desktop GL composition with synthetic frames and an optional live flight."""

import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest


def send_frames():
    assert '--opengl' in sys.argv
    fd = int(sys.argv[sys.argv.index('--frame-fd') + 1])
    width, height = 320, 240
    palette = bytearray(1024)
    for index, rgb in [(1, (0, 0, 255)), (2, (0, 255, 0)),
                       (3, (255, 0, 0)), (131, (255, 255, 0))]:
        palette[4 * index:4 * index + 3] = bytes(rgb)
    pixels = bytes([1]) * width * height
    # Principal point (160,120), focal length 160 pixels, near plane z=16.
    stream = bytearray(struct.pack('<hhhhI', -640, -480, 40, -40, 16))

    def face(priority, colour, *points):
        stream.extend(struct.pack('<BBH', len(points), colour, priority))
        for x, y in points:
            stream.extend(struct.pack('<hh', x, y))

    def camera(priority, colour, *points):
        stream.extend(struct.pack('<IBBh', 0, len(points), colour, priority))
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
    face(5, 2, (0, 0), (1120, 0), (1120, 960), (0, 960))
    camera(-1, 1, (-16, 12, 16), (16, 12, 16), (16, -12, 16), (-16, -12, 16))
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
        env = dict(os.environ, SDL_VIDEO_DRIVER='offscreen', SDL_AUDIO_DRIVER='dummy')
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

    start, = struct.unpack_from('<I', bmp, 10)
    w, h, _, bits = struct.unpack_from('<iiHH', bmp, 18)
    assert (w, abs(h), bits) == (640, 480, 32)

    def pixel(x, y, expected):
        row = h - 1 - y if h > 0 else y
        offset = start + 4 * (row * w + x)
        actual = tuple(bmp[offset:offset + 3][::-1])
        assert actual == expected, (x, y, expected, actual)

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
    pixel(450, 180, red)
    pixel(540, 180, green)  # foreshortening
    pixel(580, 240, red)
    return 0


ROOT = Path(__file__).resolve().parents[1]
GAME = Path(os.environ.get("A10_CUBA_DATA_DIR", ROOT / "data/disc/A-10Cuba"))
RUNNER = Path(os.environ.get("A10_PE32_RUNNER", ROOT / "build/a10-pe32-native"))
HOST = ROOT / "build/a10-sdl-host"


@unittest.skipUnless(RUNNER.is_file() and shutil.which("qemu-i386")
                     and (GAME / "A10Cuba.exe").is_file() and (GAME / "A10Sim.dll").is_file(),
                     "requires i386 runner, qemu-i386 and game files")
class FlightTests(unittest.TestCase):

    def cockpit(self, *sizes):
        read_fd, write_fd = os.pipe()
        keys, send = os.pipe2(os.O_NONBLOCK)
        with (os.fdopen(read_fd, 'rb') as frames, os.fdopen(write_fd, 'wb') as output,
              os.fdopen(keys, 'rb') as inputs, os.fdopen(send, 'wb', buffering=0) as events):
            options = ["--resizable", "--input-fd", "0"] if sizes else []
            with subprocess.Popen(
                    ["qemu-i386", RUNNER, GAME / "A10Cuba.exe", GAME / "A10Sim.dll",
                     "--run-entry", "--auto-accept", "--mission", "1", "--screen", "640x480",
                     "--opengl", "--frame-fd", str(write_fd), *options], pass_fds=(write_fd,),
                    stdin=inputs, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as game:
                output.close()
                results = []
                expected = 640
                try:
                    for _ in range(40):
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
                            self.assertFalse(results, "lost GL during resize")
                            continue
                        words, tint = struct.unpack('<II', frames.read(8))
                        stream = frames.read(4 * words)
                        mask = frames.read(w * h)
                        # Allow initial panel setup and old frames in transit.
                        if w != expected or (not results and 2 not in mask):
                            continue
                        results.append((w, h, pixels, mask, stream, tint))
                        if len(results) > len(sizes):
                            return results
                        width, height, expected = sizes[len(results) - 1]
                        events.write(struct.pack('<4I', 8, width, height, 0))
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
        self.assertTrue(overlay)
        self.assertNotEqual(world, glass)
        self.assertEqual(glass, {pixel | tint for pixel in world})

        # Off-centre cockpit projection, before the game rounds depth.
        self.assertEqual(struct.unpack_from('<hhhhI', stream), (-1280, -424, 188, -188, 16))
        offset = 12
        depths = []
        while offset < len(stream):
            camera = stream[offset] == 0
            if camera:
                offset += 4
            count = stream[offset]
            self.assertTrue(3 <= count <= 150)
            offset += 4
            if camera:
                for _ in range(count):
                    depths.append(struct.unpack_from('<iii', stream, offset)[2])
                    offset += 12
            else:
                offset += 4 * count
        self.assertEqual(offset, len(stream))
        self.assertLess(min(depths), 0)  # includes vertices behind the eye
        self.assertGreater(max(depths), 65535)  # distant terrain needs wide coordinates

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
