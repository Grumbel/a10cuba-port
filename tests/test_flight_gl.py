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
    stream = bytearray()

    def face(priority, colour, *points):
        stream.extend(struct.pack('<BBH', len(points), colour, priority))
        for x, y in points:
            stream.extend(struct.pack('<hh', x, y))

    # Red L in front of a green rectangle submitted later. Coordinates
    # are in quarter pixels. A half-pixel edge tests output resolution.
    face(12000, 3, (80, 80), (960, 80), (960, 320), (400, 320),
         (400, 640), (80, 640))
    face(5, 2, (0, 0), (1120, 0), (1120, 960), (0, 960))
    mask = bytearray(width * height)
    for y in range(height):
        for x, layer in [(40, 1), (80, 2), (120, 3)]:
            mask[y * width + x:y * width + x + 10] = bytes([layer]) * 10

    with os.fdopen(fd, 'wb') as pipe:
        # Startup uses a normal indexed frame and SDL's own context.
        for tag in (0xa10f0001, 0xa10f0004):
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
        for incompatible in (['--stereo'], ['--vr-sim', '0,0,0']):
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
    return 0


ROOT = Path(__file__).resolve().parents[1]
GAME = Path(os.environ.get("A10_CUBA_DATA_DIR", ROOT / "data/disc/A-10Cuba"))
RUNNER = Path(os.environ.get("A10_PE32_RUNNER", ROOT / "build/a10-pe32-native"))
HOST = ROOT / "build/a10-sdl-host"


class FlightTests(unittest.TestCase):

    @unittest.skipUnless(HOST.is_file() and RUNNER.is_file() and shutil.which("qemu-i386")
                         and (GAME / "A10Cuba.exe").is_file() and (GAME / "A10Sim.dll").is_file(),
                         "requires host, i386 runner, qemu-i386 and game files")
    def test_live_cockpit(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "cockpit.bmp"
            result = subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "1",
                 "--opengl", "--screen", "1280x960", "--max-frames", "24", "--snapshot", path],
                env=dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_AUDIO_DRIVER="dummy"),
                capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            data = path.read_bytes()
        start, = struct.unpack_from("<I", data, 10)
        width, height, _, bits = struct.unpack_from("<iiHH", data, 18)
        # An indexed fallback snapshot would have the 1152x870 art size.
        self.assertEqual((width, abs(height), bits), (1280, 960, 32))

        def colours(y):
            row = height - 1 - y if height > 0 else y
            offset = start + 4 * width * row
            return {data[i:i+3] for i in range(offset, offset + 4 * width, 4)}

        # Hangar and sky above the instruments, populated panel below.
        self.assertTrue(any(b > 240 and g > 210 and r < 200 for b, g, r in colours(10)))
        self.assertGreater(len(colours(750)), 15)


if __name__ == '__main__':
    if '--frame-fd' in sys.argv:
        send_frames()
    else:
        sys.exit(check(sys.argv[1]))
