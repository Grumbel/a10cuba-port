# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later

"""Drive the Tactical Map with a made-up mission database."""

import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
PLANNER = Path(sys.argv.pop(1) if len(sys.argv) > 1 and "planner" in sys.argv[1]
               else ROOT / "build/a10-mission-planner").resolve()


class Builder:
    """Lay out one mission with an A-10 that flies a three point path."""

    NAMES = ("root WORLD ORDNANCE miss0 miss1 u1 u2 p1 chit a10 path side V1 V3 alt "
             "takeOff land").split()

    def __init__(self):
        self.out = bytearray(0x14)
        self.symbols = b""
        self.ids = {}
        for name in self.NAMES:
            self.ids[name] = len(self.symbols)
            self.symbols += name.encode() + b"\0"

    def put(self, data):
        while len(self.out) % 4:
            self.out.append(0)
        offset = len(self.out)
        self.out += data
        return offset

    def tokens(self, *tokens):
        words = b""
        for name, *args in tokens:
            words += struct.pack(f"<HH{len(args)}i", self.ids[name], len(args), *args)
        return self.put(words), len(tokens)

    def group(self, name, children=(), tokens=()):
        entries = b"".join(
            struct.pack("<H9h3iI", 0, 16384, 0, 0, 0, 16384, 0, 0, 0, 16384, x, 0, z, node)
            for node, x, z in children)
        array = self.put(entries)
        props, count = self.tokens(*tokens) if tokens else (0, 0)
        return self.put(struct.pack("<BBHHHIIIIII", 1, 0, self.ids[name], len(children),
                                    count, len(children), array, props, 0, 0, 0))

    def build(self):
        points = self.put(struct.pack("<12h", -8000, 0, 0, 0, 0, 8000, 8000, 0, 0, 0, 16384, 0))
        indices = self.put(struct.pack("<3H", 0, 1, 2))
        face = self.put(struct.pack("<HHIH8x", 0, 0, indices, 3))
        lod = self.put(struct.pack("<BBHiihhIhhI", 3, 0, 0, 0, 264000, 3, -4, points, 1, 1, face))
        script, count = self.tokens(("V1",), ("takeOff",), ("alt", 800), ("V3",), ("land",))
        leaf = self.put(struct.pack("<BBHHHIIIIII", 2, 0, self.ids["p1"], 0, count, 0,
                                    264000, 0, lod, 0, 0) + struct.pack("<I", script))
        # Token count is at +6, the script at +0x20.
        ordnance = self.group("ORDNANCE", [(leaf, 0, 0)])
        unit = (("chit",), ("a10",), ("path",), ("p1",))
        missions = []
        for name in ("miss0", "miss1"):
            units = [(self.group("u1", tokens=unit), -128000, 0),
                     (self.group("u2", tokens=unit), 128000, 0)]
            missions.append((self.group(name, units, [("side", 1)]), 0, 0))
        world = self.group("WORLD", missions)
        root = self.group("root", [(world, 0, 0), (ordnance, 0, 0)])
        table = self.put(self.symbols)
        struct.pack_into("<IIHIHI", self.out, 0, 0x1A4F92ED, root, len(self.symbols), table, 0, 0)
        return bytes(self.out)


@unittest.skipUnless(PLANNER.is_file(), "a10-mission-planner is not built")
class PlannerTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="a10 plan ")
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)
        self.db = self.dir / "CubaModels.db"
        self.db.write_bytes(Builder().build())

    def run_planner(self, *args, script=""):
        (self.dir / "input").write_text(script)
        env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_RENDER_DRIVER="software")
        return subprocess.run([PLANNER, *map(str, args), "--input", self.dir / "input"],
                              env=env, capture_output=True, text=True, timeout=30)

    def test_edits_are_saved_and_fly_names_the_mission(self):
        plan, name = self.dir / "plan.db", self.dir / "name"
        shot = self.dir / "shot.bmp"
        # 928x780 map: the frame centres on (0, 64000).
        result = self.run_planner(self.db, "-o", plan, "--mission", "miss1",
                                  "--mission-file", name,
                                  script="shift 464 700 key E key F")
        self.assertEqual(result.returncode, 10, result.stderr)
        self.assertEqual(name.read_text(), "2\n")
        data = plan.read_bytes()
        self.assertGreater(len(data), self.db.stat().st_size)
        self.assertIn(b"\0plan0\0", data)
        result = self.run_planner(plan, "--mission", "miss1", "--snapshot", shot)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(shot.read_bytes()[:2], b"BM")

    def test_looking_does_not_write(self):
        plan = self.dir / "plan.db"
        result = self.run_planner(self.db, "-o", plan, script="click 464 390 key TAB key G")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(plan.exists())

    def test_bad_input_is_reported(self):
        self.db.write_bytes(b"nonsense")
        self.assertEqual(self.run_planner(self.db).returncode, 1)
        self.assertEqual(self.run_planner().returncode, 2)


if __name__ == "__main__":
    unittest.main()
