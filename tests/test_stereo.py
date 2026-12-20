# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later

"""Exercise the two software passes when local game files are available."""

import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
GAME = Path(os.environ.get("A10_CUBA_DATA_DIR", ROOT / "data/disc/A-10Cuba"))
RUNNER = Path(os.environ.get("A10_PE32_RUNNER", ROOT / "build/a10-pe32-native"))
HOST = ROOT / "build/a10-sdl-host"


@unittest.skipUnless(HOST.is_file() and RUNNER.is_file() and shutil.which("qemu-i386")
                     and (GAME / "A10Cuba.exe").is_file() and (GAME / "A10Sim.dll").is_file(),
                     "requires the SDL host, i386 runner, qemu-i386 and extracted game")
class StereoTests(unittest.TestCase):
    def eyes(self, *args, size=(640, 480), driver="dummy", frames=55):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "pair.bmp"
            result = subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "1",
                 "--max-frames", str(frames), "--snapshot", path, *args],
                env=dict(os.environ, SDL_VIDEO_DRIVER=driver, SDL_AUDIO_DRIVER="dummy",
                         SDL_RENDER_DRIVER="software"),
                capture_output=True, timeout=30)
            if driver == "offscreen" and b"built without OpenXR" in result.stderr:
                self.skipTest("host built without OpenXR")
            self.assertEqual(result.returncode, 0, result.stderr)
            data = path.read_bytes()
        start, = struct.unpack_from("<I", data, 10)
        width, height, _, bits = struct.unpack_from("<iiHH", data, 18)
        self.assertEqual((width, abs(height), bits), (2 * size[0], size[1], 32))
        rows = [data[i:i + width * 4] for i in range(start, len(data), width * 4)]
        self.assertEqual(len(rows), size[1])
        if height > 0:
            rows.reverse()
        middle = 4 * size[0]
        return [row[:middle] for row in rows], [row[middle:] for row in rows]

    def test_vr_views(self):
        def preview(pose):
            return self.eyes("--vr-sim", pose, size=(864, 864), driver="offscreen")

        def first_change(row, start, end):
            return next(x for x in range(start, end)
                        if row[4*x:4*x+4] != row[4*x-4:4*x])

        left, right = preview("0,0,0")
        # A nearby panel has more disparity than the arch above it.
        arch = first_change(left[160], 40, 130) - first_change(right[160], 40, 130)
        panel = first_change(left[600], 210, 290) - first_change(right[600], 210, 290)
        self.assertGreater(arch, 0)
        self.assertGreater(panel, arch)
        # Looking right moves the blue attitude indicator out of the centre.
        def blue_pixels(rows):
            return sum(row[x] > 180 and row[x+2] < 80
                       for row in rows[575:605] for x in range(390*4, 470*4, 4))

        self.assertGreater(blue_pixels(left), 100)
        turned, _ = preview("55,-10,0")
        self.assertEqual(blue_pixels(turned), 0)

    def test_vr_high_resolution(self):
        pair = self.eyes("--vr-sim", "0,0,0,2160x2360", size=(2160, 2360),
                         driver="offscreen", frames=18)
        # The sloping canopy against the sky advances by 1-2 pixels per
        # row. An enlarged low-resolution image repeats or blurs this edge.
        for rows in pair:
            edges = []
            for row in rows[480:600]:
                edge = next(x for x in range(1, 400) if row[4*x] < 140)
                self.assertGreater(row[4*edge-4] - row[4*edge], 150)
                edges.append(edge)
            self.assertGreater(len(set(edges)), 110)

    def test_zero_offset(self):
        # The scenery manager used to add objects between passes here.
        left, right = self.eyes("--eye-offset", "0")
        self.assertTrue(left == right, "zero-offset frames differ")

    def test_eye_order(self):
        # The near hangar's left edge falls between the HUD supports.
        # Locate the edge independently so timing or palette changes between
        # runs do not affect the sign check.
        def edge(rows):
            row = rows[100]
            return next(x for x in range(250, 285)
                        if row[4*x:4*x+4] != row[4*x-4:4*x])

        for args, sign in [(("--stereo",), 1), (("--eye-offset", "-16", "--stereo"), -1)]:
            with self.subTest(args=args):
                first, second = self.eyes(*args)
                self.assertGreater(sign * (edge(first) - edge(second)), 0)
                self.assertTrue(first[300:] == second[300:], "instrument panels differ")
