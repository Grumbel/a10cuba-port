# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later

"""Drive the start screen, the port's menu and the importer with made-up game
files. The runner is a stand-in that prints what it was started with."""

import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

# Somebody may touch a real gamepad while the tests run.
os.environ["SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT"] = "0x0001/0x0001"

ROOT = Path(__file__).resolve().parents[1]
HOST = Path(sys.argv.pop(1) if len(sys.argv) > 1 and "host" in sys.argv[1]
            else ROOT / "build/a10-sdl-host").resolve()
sys.path[:0] = [str(ROOT / "tests"), str(ROOT / "tools")]
import a10import  # noqa: E402
from test_a10mac import build_container, build_theater  # noqa: E402
from test_mission_planner import Builder  # noqa: E402


def resource_fork(items):
    """AppleDouble file with (type, id, bytes) resources."""
    body, refs = b"", {}
    for kind, number, data in items:
        refs.setdefault(kind, []).append((number, len(body)))
        body += struct.pack(">I", len(data)) + data
    types = struct.pack(">H", len(refs) - 1)
    lists, start = b"", 2 + 8 * len(refs)
    for kind, entries in refs.items():
        types += struct.pack(">4sHH", kind, len(entries) - 1,
                             start + len(lists))
        for number, at in entries:
            lists += struct.pack(">hHII", number, 0xffff, at, 0)
    table = types + lists
    header = struct.pack(">4I", 256, 256 + len(body), len(body),
                         28 + len(table))
    fork = (header.ljust(256, b"\0") + body + bytes(24)
            + struct.pack(">HH", 28, 28 + len(table)) + table)
    return (struct.pack(">II16xH", 0x00051607, 0x20000, 1)
            + struct.pack(">3I", 2, 38, len(fork)) + fork)


class StartMenuTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.tmp = Path(directory.name)
        self.data = self.tmp / "data"
        self.data.mkdir()
        self.cuba = self.tmp / "A-10Cuba"
        (self.cuba / "Missions").mkdir(parents=True)
        for name in a10import.CUBA_FILES:
            (self.cuba / name).write_text("original")
        mac = self.tmp / "mac"
        mac.mkdir()
        self.theater = mac / "Germany"
        self.theater.write_bytes(build_theater(b"germny", (0, 2, 1)))
        (mac / "Germany.rsrc").write_bytes(resource_fork([
            (b"STR ", 1000, b"\7Prelude"), (b"STR ", 1002, b"\5Third"),
            (b"Bref", 1002, "Heading 128° “now”.\rGo".encode("mac_roman"))]))

    def run_host(self, script, *args, status=0, frames=None):
        """Returns what each start of the runner flew: (directory, mission).

        The mission ends after FRAMES pictures, if given."""
        if not HOST.exists():
            self.skipTest(f"{HOST} has not been built")
        (self.tmp / "script").write_text(script)
        log = self.tmp / "log"
        log.write_text("")
        runner = self.tmp / "runner"
        # Frames of 640x480, then the game's mission list, which is not
        # answered: the host ends the process.
        runner.write_text(f"""#!{sys.executable}
import os, struct, sys
with open({str(log)!r}, "a") as log:
    print(*sys.argv[1:], sep="\\t", file=log)
frame = struct.pack("<III", 0xa10f0001, 640, 480) + bytes(1024 + 640 * 480)
os.set_blocking(4, False)
with os.fdopen(3, "wb") as pipe, open({str(self.tmp / "input")!r}, "ab", 0) as got:
    for _ in range({frames or 10**9}):
        pipe.write(frame)
        try:
            got.write(os.read(4, 1 << 20))
        except BlockingIOError:
            pass
    os.set_blocking(4, True)
    pipe.write(struct.pack("<III", 0xa10f0002, 1, 0))
    pipe.flush()
    os.read(4, 1 << 20)
    while os.read(4, 1 << 20): pass
""")
        runner.chmod(0o755)
        result = subprocess.run(
            [str(HOST), "--data", str(self.data), "--game-dir",
             str(self.data / "game"), "--importer",
             str(ROOT / "tools/a10import.py"), "--runner", str(runner),
             "--no-qemu", "--config-dir", str(self.tmp / "config"),
             "--user-data-dir", str(self.tmp / "own"),
             "--script", str(self.tmp / "script"), *map(str, args)],
            env=dict(os.environ, SDL_VIDEO_DRIVER="dummy",
                     SDL_AUDIO_DRIVER="dummy", SDL_RENDER_DRIVER="software"),
            capture_output=True, text=True, check=False, timeout=60)
        self.assertEqual(result.returncode, status, result.stderr)
        self.stdout = result.stdout
        flights = []
        self.loadouts = []
        for line in log.read_text().splitlines():
            args = line.split("\t")
            mission = (args[args.index("--mission") + 1]
                       if "--mission" in args else None)
            self.loadouts.append(args[args.index("--loadout") + 1]
                                 if "--loadout" in args else None)
            flights.append((Path(args[0]).parent.name, mission))
        return flights

    def test_nothing_installed(self):
        self.assertEqual(self.run_host("key Return\nkey E\nwait 3\nquit\n"), [])

    def test_add_files_and_choose(self):
        flights = self.run_host(
            f"drop {self.cuba}\ndrop {self.theater}\n"
            "key Right\nkey Down\nkey Down\nkey Return\nwait 10\nquit\n")
        # Theaters have 4 training missions before their own.
        self.assertEqual(flights, [("flown-germany", "7")])
        flown = self.data / "flown-germany"
        self.assertIn(b"germny0",
                      (flown / "Missions/CubaModels.db").read_bytes())
        # The installed game is untouched, and shared where it is the same.
        game = self.data / "game"
        self.assertEqual((game / "Missions/CubaModels.db").read_text(),
                         "original")
        self.assertTrue((flown / "A10Cuba.exe").samefile(game / "A10Cuba.exe"))
        self.assertEqual(list(self.data.rglob("*.part")), [])

    def test_theater_needs_cuba(self):
        self.assertEqual(self.run_host(
            f"drop {self.theater}\nkey Right\nkey Return\nwait 3\nquit\n"), [])

    def test_failed_import_goes_on(self):
        shot = self.tmp / "shot.bmp"
        self.run_host(f"drop /nonexistent\nkey Right\nsnapshot {shot}\n"
                      "wait 2\nquit\n")
        self.assertEqual(shot.read_bytes()[:2], b"BM")

    def install(self):
        for source in (self.cuba, self.theater):
            result = self.run_import(source)
            self.assertEqual(result.returncode, 0, result.stdout)
        # Two missions with units that have flight paths.
        (self.data / "theaters/germany/CubaModels.db").write_bytes(
            Builder().build())

    def test_everything_in_one_window(self):
        """Start screen, map, flight, map again, start screen, flight."""
        self.install()
        flights = self.run_host(
            "key Right\nkey E\nwait 3\nkey F\nwait 10\n"
            # The menu: Restart is entry 8, then the map, then the start.
            "key Pause\n" + 7 * "key Down\n" +
            "key Return\nwait 3\nkey Return\nwait 10\n"
            "key Alt+M\nkey Up\nkey Up\nkey Up\nkey Return\nkey Return\n"
            "wait 3\nkey PageDown\nkey F\nwait 10\n"
            "pad start\npad dpup\npad dpup\npad a\npad a\nwait 3\n"
            "key Return\nwait 3\n"
            "key Left\nkey Return\nwait 10\nquit\n")
        self.assertEqual(flights, [
            ("planned-germany", "5"), ("planned-germany", "5"),
            ("planned-germany", "6"), ("game", "1")])

    def test_training_has_its_own_plan(self):
        self.install()
        training = self.data / "game/Missions/CubaTrainingModels.db"
        original = Builder().build(["miss0"] * 22)
        training.write_bytes(original)
        # The second one, then the next in the map, and nothing after the last.
        edit = ("wait 2\nkey Tab\nclick 1000 154\nkey Delete\n" + 3 * "key PageDown\n" +
                "key F\nwait 5\nquit\n")
        self.assertEqual(self.run_host("key Down\nkey E\n" + edit),
                         [("planned-training", "4")])
        self.assertEqual(training.read_bytes(), original)
        plan = (self.data / "plan-training.db").read_bytes()
        self.assertNotEqual(plan, original)
        planned = self.data / "planned-training/Missions"
        self.assertEqual((planned / training.name).read_bytes(), plan)
        self.assertEqual((planned / "CubaModels.db").read_text(), "original")
        self.assertEqual(self.run_host("wait 2\nkey F\nwait 5\nquit\n", "--plan",
                                       "--mission", "1"), [("planned-training", "1")])

    def test_plan_keeps_the_original(self):
        self.install()
        original = (self.data / "theaters/germany/CubaModels.db").read_bytes()
        plan = self.data / "plan-germany.db"
        # Select a unit, then delete the first waypoint in its list.
        edit = ("wait 2\nkey Tab\nclick 1000 154\nkey Delete\nkey F\n"
                "wait 5\nquit\n")
        args = ("--theater", "germany", "--mission", "1", "--plan")
        self.assertEqual(self.run_host(edit, *args), [("planned-germany", "5")])
        self.assertEqual((self.data / "planned-germany/Missions/CubaModels.db")
                         .read_bytes(), plan.read_bytes())
        self.assertNotEqual(plan.read_bytes(), original)
        self.assertEqual((self.data / "theaters/germany/CubaModels.db")
                         .read_bytes(), original)
        self.assertEqual((self.data / "flown-germany/Missions/CubaModels.db")
                         .read_bytes(), original)
        self.assertEqual((self.data / "game/Missions/CubaModels.db")
                         .read_text(), "original")

    def test_unsaved_plan_is_not_lost_at_once(self):
        self.install()
        edit = "wait 2\nkey Tab\nclick 1000 154\nkey Delete\n"
        args = ("--theater", "germany", "--mission", "1", "--plan")
        # Leaving asks once, for Escape and for Quit in the menu.
        for leave, end in (("key Escape\nwait 3\n", "quit\n"),
                           ("key Pause\nkey Up\nkey Return\nwait 3\n", "")):
            with self.subTest(leave=leave):
                self.assertEqual(
                    self.run_host(edit + leave + "key F\nwait 5\nquit\n", *args),
                    [("planned-germany", "5")])
                self.assertEqual(
                    self.run_host(edit + leave + leave + end, *args), [])

    def test_map_returns_to_the_start_screen(self):
        self.install()
        flights = self.run_host("key Right\nkey E\nwait 2\nkey Escape\n"
                                "wait 2\nkey Return\nwait 5\nquit\n")
        self.assertEqual(flights, [("flown-germany", "5")])

    def test_network_arenas(self):
        self.install()
        # The last game on the list; it has no flight paths to edit.
        self.assertEqual(
            self.run_host("key Left\nkey Left\nkey Down\nkey Down\nkey Down\nkey Down\n"
                          "key E\nwait 3\nkey Return\nwait 5\nquit\n"),
            [("game", "20")])

    def test_end_mission_returns_to_the_start_screen(self):
        self.install()
        # Each mission ends by itself; the start screen has it selected.
        flights = self.run_host("key Down\nkey Return\nwait 40\nkey Down\n"
                                "key Return\nwait 40\nquit\n", frames=10)
        self.assertEqual(flights, [("game", "2"), ("game", "3")])
        flights = self.run_host("wait 40\nkey Down\nkey Return\nwait 40\nquit\n",
                                "--theater", "germany", "--mission", "1", frames=10)
        self.assertEqual(flights, [("flown-germany", "5"), ("flown-germany", "6")])

    def install_weapons(self):
        self.install()
        bitmap = struct.pack("<2sIIIIiiHHIIiiII", b"BM", 58, 0, 54, 40, 1, 1, 1, 24, 0,
                             4, 0, 0, 0, 0) + bytes(4)
        for name in ("140", "WEPDESCDS"):
            path = self.data / f"ui/bmp/{name}.bmp"
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(bitmap)
        loads = self.data / "game/LoadOuts"
        loads.mkdir(exist_ok=True)
        usual = (1, 6, 3, 9, 15, 0, 15, 9, 3, 6, 1)
        (loads / "Default.lod").write_bytes(struct.pack("<11BI", *usual, 1350))
        (loads / "Default01Air.lod").write_bytes(struct.pack("<11BI", *usual, 1500))
        return ",".join(map(str, usual)) + ","

    def test_saved_weapons(self):
        default = self.install_weapons()
        saved = self.tmp / "own/loadouts"
        ok, fly = "key Return\nwait 2\n", "key Return\nwait 40\n"
        # Save the default twice, which is one entry, and an empty aircraft.
        self.run_host("key W\nwait 2\nkey S\nkey S\nkey U\nkey S\n" + ok + "quit\n")
        lines = [default[:-1].replace(",", " "), " ".join("0" * 11)]
        self.assertEqual(saved.read_text().splitlines(), lines)
        # Another run takes the second for another mission, with its own fuel.
        self.run_host(4 * "key Down\n" + "key W\nwait 2\nkey 2\n" + ok + fly +
                      "quit\n", frames=10)
        self.assertEqual(self.loadouts, ["0," * 11 + "1500"])
        # From the list: Up wraps to the last; Return takes it, then is OK.
        self.run_host("key W\nwait 2\nkey Up\nkey Return\n" + ok + fly +
                      "quit\n", frames=10)
        self.assertEqual(self.loadouts, ["0," * 11 + "1350"])
        # Delete asks once, and forgets the question after another key.
        choose = "key W\nwait 2\nkey 1\n"
        self.run_host(choose + "key Delete\nkey Up\nkey Down\nkey Delete\nquit\n")
        self.assertEqual(saved.read_text().splitlines(), lines)
        self.run_host(choose + "key Delete\nkey Delete\nquit\n")
        self.assertEqual(saved.read_text().splitlines(), lines[1:])
        # Damaged lines are left out, and there is room for eight.
        saved.write_text("junk\n1 2 99\n" + lines[1] + "\n")
        change = "key S\nkey Right\n"
        self.run_host("key W\nwait 2\n" + 12 * change + "quit\n")
        self.assertEqual(len(saved.read_text().splitlines()), 8)

    def test_weapons(self):
        default = self.install_weapons()
        fly = "key Return\nwait 40\n"
        # Without a choice each mission has its default.
        self.run_host(fly + 4 * "key Down\n" + fly + "quit\n", frames=10)
        self.assertEqual(self.loadouts, [default + "1350", default + "1500"])
        # Another weapon at station 1; Cancel; the choice belongs to that mission.
        change = "key W\nwait 2\nkey Left\n"
        self.run_host(change + "key Return\nwait 2\n" + fly +
                      "key Down\n" + change + "key Escape\nwait 2\n" + fly +
                      "key Up\n" + fly + "key Right\n" + fly + "quit\n", frames=10)
        self.assertEqual(self.loadouts[0].split(",")[1:],
                         (default + "1350").split(",")[1:])
        self.assertNotEqual(self.loadouts[0], default + "1350")
        self.assertEqual(self.loadouts[1:], [default + "1350", self.loadouts[0],
                                             default + "1500"])
        # Restart, entry 8 of the menu, keeps them. D is the default again.
        restart = "key Pause\n" + 7 * "key Down\n" + "key Return\nkey Return\nwait 10\n"
        flights = self.run_host("key W\nwait 2\nkey U\nkey Return\nwait 2\n"
                                "key Return\nwait 10\n" + restart + "quit\n")
        self.assertEqual(flights, [("game", "1")] * 2)
        self.assertEqual(self.loadouts, ["0," * 11 + "1350"] * 2)
        self.run_host("key W\nwait 2\nkey U\nkey Return\nwait 2\nkey W\nwait 2\n"
                      "key D\nkey Return\nwait 2\n" + fly + "quit\n", frames=10)
        self.assertEqual(self.loadouts, [default + "1350"])

    def test_command_line(self):
        self.install()
        fly = "wait 5\nquit\n"
        self.assertEqual(self.run_host(fly, "--theater", "germany", "--mission",
                                       "2"), [("flown-germany", "6")])
        self.assertEqual(self.run_host(fly, "--mission", "3"), [("game", "3")])
        self.assertEqual(self.run_host(fly, "--mission", "20"), [("game", "20")])
        self.run_host(fly, "--mission", "21", status=2)
        self.run_host(fly, "--theater", "germany", "--mission", "4", status=2)
        self.run_host(fly, "--plan", "--mission", "17", status=2)
        # Asked for on the command line, the headset must work.
        self.run_host(fly, "--mission", "1", "--vr", status=1)

    def test_stick_sensitivity(self):
        """What the game gets from the sticks, before and after the menu."""
        self.install()
        sticks = ("axis leftx 0.5\naxis lefty 1\naxis rightx -0.5\n"
                  "wait 10\n")
        menu = ("key Pause\n" + 6 * "key Down\n" + "key Return\n" +
                2 * "key Down\n" + 3 * "key Left\n" + 2 * "key Escape\n")
        self.run_host("plug\nkey Right\nkey Return\nwait 20\n" + sticks +
                      menu + "wait 5\n" + sticks + "quit\n")
        self.assertIn("gamepad-sensitivity = 40\n",
                      (self.tmp / "config/config").read_text())
        data = (self.tmp / "input").read_bytes()
        moved = {(axis, value - 32767) for kind, axis, value, _ in
                 struct.iter_unpack("<4I", data[:len(data) // 16 * 16])
                 if kind == 4}  # INPUT_JOY_AXIS
        half, soft = 16383, 9009    # 0.4 * 0.5 + 0.6 * 0.5 ** 3
        for axis, value in ((0, half), (1, 32767), (3, -half), (0, soft),
                            (3, -soft)):
            self.assertTrue(any(a == axis and abs(v - value) <= 2
                                for a, v in moved), (axis, value, moved))
        self.assertEqual({abs(v) for a, v in moved if a == 1}, {0, 32767})

    def test_settings_are_kept(self):
        self.install()
        config = self.tmp / "config/config"
        volume = ("key Pause\nkey Down\nkey Down\nkey Return\nkey Left\n"
                  "key Escape\nkey Escape\nwait 2\nquit\n")
        self.run_host(volume)
        self.assertIn("master-volume = 90\n", config.read_text())
        self.run_host(volume, "--fullscreen", "--original")
        text = config.read_text()
        self.assertIn("master-volume = 80\n", text)
        # Options of the command line are for one run.
        self.assertIn("fullscreen = 0\n", text)
        self.assertIn("3d-view = 2\n", text)
        # The key that older versions wrote, always and with 1 by default.
        for old, view in (0, 0), (1, 2):
            config.write_text(f"opengl = {old}\n")
            self.run_host(volume)
            self.assertIn(f"3d-view = {view}\n", config.read_text())
        config.write_bytes(b"x" * 600)
        self.run_host(volume)
        self.assertTrue(config.with_name("config.bad").exists())
        self.assertIn("master-volume = 90\n", config.read_text())

    def test_titles_and_briefings(self):
        a10import.import_theater(str(self.theater), str(self.data),
                                 str(self.tmp))
        target = self.data / "theaters/germany"
        self.assertEqual((target / "titles.txt").read_text(),
                         "Prelude\nGermany 2\nThird\n")
        self.assertEqual((target / "briefing3.txt").read_text(),
                         'Heading 128° "now".\nGo\n')
        self.assertEqual(sorted(p.name for p in target.iterdir()),
                         ["CubaModels.db", "CubaTerrain.db", "briefing3.txt",
                          "titles.txt"])

    def run_import(self, *args):
        return subprocess.run(
            [sys.executable, "-I", str(ROOT / "tools/a10import.py"), "--data",
             str(self.data), *map(str, args)],
            capture_output=True, text=True, check=False)

    def test_unusable_files_are_explained(self):
        code = self.tmp / "Germany PPC"
        code.write_bytes(b"Joy!peffpwpc")
        result = self.run_import(code)
        self.assertEqual(result.returncode, 1)
        self.assertIn('without "PPC"', result.stdout)
        simulator = self.tmp / "macsim1.3"
        simulator.write_bytes(build_container([], b"macsim1.3", b""))
        self.assertIn("without missions", self.run_import(simulator).stdout)
        (self.cuba / "A10Sim.dll").unlink()
        result = self.run_import(self.cuba)
        self.assertEqual(result.returncode, 1)
        self.assertIn("A10Sim.dll is missing", result.stdout)
        self.assertEqual(list(self.data.iterdir()), [])

    def test_find_skips_what_is_there(self):
        result = self.run_import("--find", self.tmp)
        self.assertIn("A-10 Cuba! is ready", result.stdout)
        self.assertEqual(self.run_import("--find", self.tmp).stdout, "")


if __name__ == "__main__":
    unittest.main()
