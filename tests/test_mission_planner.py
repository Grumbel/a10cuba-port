# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later

"""Drive the Tactical Map and `a10cuba --plan` with made-up game files."""

import os
from pathlib import Path
import stat
import struct
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
PLANNER = Path(sys.argv.pop(1) if len(sys.argv) > 1 and "planner" in sys.argv[1]
               else ROOT / "build/a10-mission-planner").resolve()
LAUNCHER = ROOT / "scripts/a10cuba.sh"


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


class LauncherTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="a10 cuba ")
        self.addCleanup(temporary.cleanup)
        self.dir = Path(temporary.name)
        self.game = self.dir / "a10cuba-native/game"
        (self.game / "Missions").mkdir(parents=True)
        for name in ("A10Cuba.exe", "A10Sim.dll", "Missions/CubaModels.db"):
            (self.game / name).write_text("original")
        bmp = self.dir / "ui/bmp/142.bmp"
        bmp.parent.mkdir(parents=True)
        bmp.touch()
        self.tool("host", 'printf "%s\\n" "$@"')

    def tool(self, name, body):
        path = self.dir / name
        path.write_text("#!/bin/sh\n" + body + "\n")
        path.chmod(path.stat().st_mode | stat.S_IXUSR)

    def launch(self, *args):
        env = dict(os.environ, XDG_DATA_HOME=str(self.dir), A10_SDL_HOST=str(self.dir / "host"),
                   A10_MISSION_PLANNER=str(self.dir / "planner"),
                   A10_CUBA_UI_DIR=str(self.dir / "ui"))
        env.pop("A10_CUBA_DATA_DIR", None)
        return subprocess.run(["bash", str(LAUNCHER), *args], env=env, cwd=self.dir,
                              capture_output=True, text=True, timeout=30)

    # Stands in for the planner: $1 is the source, -o the plan.
    PLANNER = ('printf "%s\\n" "$@" > args; printf "%s edited" "$(cat "$1")" > "$3.new"; '
               'mv "$3.new" "$3"; while [ "$1" != --mission-file ]; do shift; done; '
               'echo 3 > "$2"; exit ')

    def test_fly_uses_the_plan_and_keeps_the_original(self):
        self.tool("planner", self.PLANNER + "10")
        result = self.launch("--plan", "--mission", "6", "--opengl")
        self.assertEqual(result.returncode, 0, result.stderr)
        args = result.stdout.splitlines()
        planned = Path(args[args.index("--game-dir") + 1])
        self.assertEqual(args[args.index("--mission") + 1], "7")
        self.assertIn("--opengl", args)
        planner_args = (self.dir / "args").read_text().splitlines()
        self.assertEqual(planner_args[planner_args.index("--mission") + 1], "2")
        self.assertEqual((planned / "Missions/CubaModels.db").read_text(), "original edited")
        self.assertEqual((self.game / "Missions/CubaModels.db").read_text(), "original")
        # Editing continues from the plan, --plan-new starts over.
        self.launch("--plan")
        plan = self.dir / "a10cuba-native/plan.db"
        self.assertEqual(plan.read_text(), "original edited edited")
        self.launch("--plan-new")
        self.assertEqual(plan.read_text(), "original edited")
        self.assertEqual(list(plan.parent.glob(".mission*")), [])

    def test_closing_the_map_does_not_fly(self):
        self.tool("planner", self.PLANNER + "0")
        result = self.launch("--plan")
        self.assertEqual((result.returncode, result.stdout), (0, ""), result.stderr)

    def test_training_missions_are_refused(self):
        self.tool("planner", "exit 9")
        self.assertEqual(self.launch("--plan", "--mission", "1").returncode, 2)

    def test_mission_is_still_passed_without_a_plan(self):
        args = self.launch("--mission", "1").stdout.splitlines()
        self.assertEqual(args[args.index("--mission") + 1], "1")


if __name__ == "__main__":
    unittest.main()
