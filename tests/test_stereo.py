# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later

"""Exercise stereo and VR rendering when local game files are available."""

import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

# Somebody may touch a real gamepad while the tests run.
os.environ["SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT"] = "0x0001/0x0001"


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
            if "--opengl" in args:
                # A software eye or a GL-only desktop can look very similar.
                for eye in (0, 1):
                    self.assertRegex(result.stderr, rb"VR eye %d: .*OpenGL polygons" % eye)
            if "--new-renderer" in args:
                for eye in (0, 1):
                    self.assertRegex(result.stderr, rb"VR eye %d: .*\(scene\)" % eye)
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
        self.check_vr_views("--original")

    def test_vr_opengl_views(self):
        self.check_vr_views("--opengl")

    def test_vr_scene_views(self):
        # The cockpit in 3D. The bow is 60 cm ahead, the instruments 75 cm.
        left, right = self.eyes("--vr-sim", "0,0,0", "--new-renderer", size=(864, 864),
                                driver="offscreen")

        def horizon(row):
            return next(x for x in range(390, 470) if row[4*x] > 180 and row[4*x+2] < 80)

        def bow(row):
            return next(x for x in range(20, 300) if row[4*x] < 100)

        panel = horizon(left[590]) - horizon(right[590])
        arch = bow(left[300]) - bow(right[300])
        self.assertGreater(panel, 20)
        self.assertGreater(arch, panel)

    def test_vr_whole_panel(self):
        # The game shows the upper or the lower part of the panel. In the
        # headset both are there, at the same place and up to date.
        def lower_part(keys):
            with tempfile.TemporaryDirectory() as directory:
                script = Path(directory) / "keys.txt"
                script.write_text(keys)
                rows, _ = self.eyes("--vr-sim", "0,-28,0", "--new-renderer", "--script", script,
                                    size=(864, 864), driver="offscreen")
            return [row[4*x:4*x+3] for row in rows[430:490] for x in range(310, 590)]

        down = "wait 10\nkeydown 2\nwait 2\nkeyup 2\n"
        looking_up, looking_down = lower_part("wait 1\n"), lower_part(down)
        bright = sum(min(pixel) > 130 for pixel in looking_down)
        self.assertGreater(bright, 300)
        different = sum(max(abs(a - b) for a, b in zip(*pixels)) > 40
                        for pixels in zip(looking_up, looking_down))
        self.assertLess(different, bright / 4)

    def test_vr_needles(self):
        # The runner leaves the needles out of the picture, the host draws
        # them. Inside the numbers of the clock is nothing but the two hands.
        rows, _ = self.eyes("--vr-sim", "-14.3,-23.3,0,1296x1296", "--new-renderer",
                            size=(1296, 1296), driver="offscreen")
        hands = sum(min(rows[645 + y][4*(673 + x):4*(673 + x)+3]) > 130
                    for y in range(-16, 17) for x in range(-16, 17) if x*x + y*y < 256)
        self.assertGreater(hands, 15)

    def check_vr_views(self, *options):
        def preview(pose, mirror):
            return self.eyes("--vr-sim", pose, *options, "--vr-mirror", mirror,
                             size=(864, 864), driver="offscreen")

        def first_change(row, start, end):
            return next(x for x in range(start, end)
                        if row[4*x:4*x+4] != row[4*x-4:4*x])

        left, right = preview("0,0,0", "2d")
        arch = first_change(left[160], 40, 170) - first_change(right[160], 40, 170)
        panel = first_change(left[600], 210, 290) - first_change(right[600], 210, 290)
        self.assertGreater(arch, 0)
        self.assertGreater(panel, 0)
        # Looking right moves the blue attitude indicator out of the centre.
        def blue_pixels(rows):
            return sum(row[x] > 180 and row[x+2] < 80
                       for row in rows[575:605] for x in range(390*4, 470*4, 4))

        self.assertGreater(blue_pixels(left), 100)
        turned, _ = preview("55,-10,0", "both")
        self.assertEqual(blue_pixels(turned), 0)
        return arch, panel

    def test_vr_high_resolution(self):
        self.check_vr_high_resolution("--original")

    def test_vr_opengl_high_resolution(self):
        self.check_vr_high_resolution("--opengl")

    def test_vr_scene_high_resolution(self):
        self.check_vr_high_resolution("--new-renderer", first=300)

    def check_vr_high_resolution(self, *options, first=480):
        pair = self.eyes(*options, "--vr-sim", "0,0,0,2160x2360", size=(2160, 2360),
                         driver="offscreen", frames=18)
        # The sloping canopy against the sky advances by 1-2 pixels per
        # row. An enlarged low-resolution image repeats or blurs this edge.
        for rows in pair:
            edges = []
            for row in rows[first:first + 120]:
                edge = next(x for x in range(1, 1000) if row[4*x] < 140)
                # One pixel can be partly covered.
                self.assertGreater(row[4*edge-8] - row[4*edge+4], 150)
                edges.append(edge)
            self.assertGreater(len(set(edges)), 110)

    def test_zero_offset(self):
        # The scenery manager used to add objects between passes here.
        left, right = self.eyes("--eye-offset", "0")
        self.assertTrue(left == right, "zero-offset frames differ")

    def test_chase_view_gear(self):
        # Switch to chase view once the mission has started. At zero eye
        # separation even the compressed landing gear must match exactly.
        read_fd, write_fd = os.pipe()
        keys, send = os.pipe2(os.O_NONBLOCK)
        with (os.fdopen(read_fd, "rb") as frames, os.fdopen(write_fd, "wb") as output,
              os.fdopen(keys, "rb") as inputs, os.fdopen(send, "wb", buffering=0) as events):
            with subprocess.Popen(
                    ["qemu-i386", RUNNER, GAME / "A10Cuba.exe", GAME / "A10Sim.dll",
                     "--run-entry", "--auto-accept", "--mission", "1",
                     "--screen", "640x480", "--eye-offset", "0",
                     "--frame-fd", str(write_fd), "--input-fd", "0"],
                    stdin=inputs, stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL, pass_fds=(write_fd,)) as game:
                output.close()
                try:
                    frame = 0
                    while frame < 32:
                        tag, w, h = struct.unpack("<III", frames.read(12))
                        if tag == 0xa10f0002:  # no gamepad
                            events.write(struct.pack("<4I", 7, w, 0, 0))
                            continue
                        self.assertEqual((tag, w, h), (0xa10f0001, 1280, 480))
                        frames.read(1024)
                        pixels = frames.read(w*h)
                        frame += 1
                        if frame in (12, 16):
                            events.write(struct.pack("<4I", 1, ord("3"), frame == 12, 0))
                finally:
                    game.terminate()
        # The runway replaces the instruments below the aircraft.
        self.assertLessEqual(len(set(pixels[410*w:410*w+640])), 3)
        for y in range(h):
            start = y*w
            self.assertTrue(pixels[start:start+640] == pixels[start+640:start+w],
                            f"chase view differs on row {y}")

    def test_eye_order(self):
        # The near hangar's left edge falls between the HUD supports.
        # Find a vertical edge across several rows. A diagonal edge can
        # cross a single row at the same column in both eyes.
        def edge(rows):
            return next(x for x in range(250, 285)
                        if sum(row[4*x:4*x+4] != row[4*x-4:4*x]
                               for row in rows[97:104]) >= 5)

        for args, sign in [(("--stereo",), 1), (("--eye-offset", "-16", "--stereo"), -1)]:
            with self.subTest(args=args):
                first, second = self.eyes(*args)
                self.assertGreater(sign * (edge(first) - edge(second)), 0)
                self.assertTrue(first[300:] == second[300:], "instrument panels differ")
