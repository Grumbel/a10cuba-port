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
    def eyes(self, *args):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "pair.bmp"
            result = subprocess.run(
                [HOST, "--runner", RUNNER, "--game-dir", GAME, "--mission", "1",
                 "--max-frames", "55", "--snapshot", path, *args],
                env=dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
                         SDL_RENDER_DRIVER="software"),
                capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            data = path.read_bytes()
        start, = struct.unpack_from("<I", data, 10)
        width, height, _, bits = struct.unpack_from("<iiHH", data, 18)
        self.assertEqual((width, abs(height), bits), (1280, 480, 32))
        rows = [data[i:i + width * 4] for i in range(start, len(data), width * 4)]
        self.assertEqual(len(rows), 480)
        if height > 0:
            rows.reverse()
        return [row[:2560] for row in rows], [row[2560:] for row in rows]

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
