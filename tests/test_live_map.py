# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later

"""The map of a running mission, with a stand-in for the simulator that
answers with reports and carries out orders (src/live_map.h)."""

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
sys.path[:0] = [str(ROOT / "tests")]
from test_mission_planner import Builder  # noqa: E402

SIMULATOR = """
import os, select, signal, struct, sys
LATE = {late}
SIZE, V1, V2, ALT = {symbols}
out, log = os.fdopen(3, "wb"), open({log!r}, "a")
units = {{5: ["a10", 1 | 2 | 4 | 16, 0, []],
         6: ["f15", 1 | 2 | 4 | 8 | 32, 1, [(-90000, 8000, 0), (90000, 8000, 0), (0, 8000, 90000)]],
         7: ["mig29", 4, 0, []]}}
places = {{5: (0, 0, 0), 6: (-120000, 8000, 30000), 7: (150000, 90, 150000)}}
script = {{5: [], 6: [V1, ALT | 1 << 16, 800], 7: []}}
tell = 0
done, viewed, speed, step, paused, shown = 0, 0, 1, 0, 0, 0
words, orders, frame = [], [], 0
def report():
    labels = [V1, V2] + list(range(SIZE + 2, SIZE + 48))
    body = [done, SIZE + 50, speed, viewed, {result}] + labels + {goals}
    for number, (name, flags, current, path) in units.items():
        x, y, z = places[number]
        body += [number, flags, 3 if number == 7 else 1, x, y, z, 16384, 0, 300, current,
                 len(path), 2 if script[number] else 0, len(script[number])]
        body += struct.unpack("3I", name.encode().ljust(12, b"\\0"))
        body += [c for p in path for c in p] + script[number]
    out.write(struct.pack("<III", 0xa10f0004, len(body), len(units)))
    out.write(b"".join(struct.pack("<I", w & 0xffffffff) for w in body))
def obey(order, count, unit, value, data):
    global viewed, speed, tell
    tell |= order in (4, 5)
    print("order", order, unit, value, *data, file=log, flush=True)
    if order == 1:
        n = data[1]
        units[unit][2] = data[0]
        units[unit][3] = [tuple(data[3 + 3 * i:6 + 3 * i]) for i in range(n)]
        script[unit] = data[3 + 3 * n:count]
    if order == 4: viewed = unit
    if order == 5: viewed = 0
    if order == 6: speed = value
def listen(wait):
    global paused, step, shown, words
    while select.select([4], [], [], wait)[0]:
        data = os.read(4, 16)
        if not data: return False
        kind, a, b, c = struct.unpack("<4I", data)
        if kind == 9 and a == 1: paused, step = b, b == 2
        if kind == 1 and a == 27: print("escape", b, file=log, flush=True)
        if kind == 9 and a == 3:
            shown = b
            print("map", b, file=log, flush=True)
        if kind == 10: words += struct.unpack("<3i", data[4:])
        if kind == 11:
            orders.append((frame + LATE, (a & 255, a >> 8, b, c, words)))
            words = []
    return True
def finish(*_):
    # The host may stop this before it has read everything.
    listen(0)
    for order in orders: obey(*order[1])
    os._exit(0)
def may_stop(allowed):
    # Never in the middle of an order.
    signal.pthread_sigmask(signal.SIG_UNBLOCK if allowed else signal.SIG_BLOCK, [signal.SIGTERM])
signal.signal(signal.SIGTERM, finish)
while True:
    may_stop(True)
    may_stop(False)
    if not listen(0.005 if paused and not step else 0): sys.exit()
    if paused and not step: continue
    step = 0
    frame += 1
    while orders and orders[0][0] <= frame:
        obey(*orders.pop(0)[1])
        done += 1
    if shown or tell: report()
    tell = 0
    may_stop(True)
    out.write(struct.pack("<III", 0xa10f0001, 640, 480) + bytes(1024 + 640 * 480))
    out.flush()
"""


@unittest.skipUnless(HOST.is_file(), "requires SDL host")
class LiveMapTest(unittest.TestCase):
    def fly(self, script, late=0, result=0, mission=5, goals=(0,) * 12):
        """Returns the orders the simulator got."""
        with tempfile.TemporaryDirectory(prefix="a10 live ") as name:
            tmp = Path(name)
            game = tmp / "game"
            (game / "Missions").mkdir(parents=True)
            build = Builder()
            data = build.build()
            (game / "Missions/CubaModels.db").write_bytes(data)
            symbols = (len(build.symbols), build.ids["V1"], len(build.symbols) + 1,
                       build.ids["alt"])
            log, runner = tmp / "log", tmp / "runner"
            log.write_text("")
            runner.write_text(f"#!{sys.executable}\n" + SIMULATOR.format(
                late=late, result=result & 0xffffffff, goals=list(goals), symbols=symbols, log=str(log)))
            runner.chmod(0o755)
            (tmp / "script").write_text(script)
            done = subprocess.run(
                [HOST, "--game-dir", game, "--runner", runner, "--no-qemu",
                 "--mission", str(mission), "--screen", "1280x800", "--config-dir", tmp / "config",
                 "--script", tmp / "script"],
                env=dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
                         SDL_RENDER_DRIVER="software"),
                capture_output=True, text=True, check=False, timeout=60)
            self.assertEqual(done.returncode, 0, done.stderr)
            self.stdout = done.stdout
            return [line.split() for line in log.read_text().splitlines()]

    def test_edit_and_return(self):
        got = self.fly("wait 3\nkey Alt+T\nwait 20\nkey P\nkey Tab\nkey Down\nkey Down\n"
                       "key Delete\nwait 20\nkey A\nkey N\nkey 3\nwait 10\nkey Escape\n"
                       "wait 5\nquit\nwait 3\nquit\n")
        path = ["order", "1", "6", "0", "1", "2", "2", "-90000", "8000", "0", "0", "8000",
                "90000"]
        self.assertEqual([line[:2] for line in got],
                         [["map", "1"], ["order", "1"], ["order", "3"], ["order", "2"],
                          ["order", "6"], ["map", "0"]])
        self.assertEqual(got[1][:len(path)], path)
        self.assertEqual(len(got[1]) - len(path), 3, "the script")
        self.assertEqual(got[2], ["order", "3", "6", "0"], "autopilot off")

    def test_slow_simulator_does_not_undo_edits(self):
        got = self.fly("wait 3\nkey Alt+T\nwait 60\nkey P\nkey Space\nwait 3\nkey Tab\nkey Down\n"
                       "key Delete\nwait 2\nkey Delete\nwait 2\nkey Escape\nwait 60\n"
                       "quit\nwait 3\nquit\n", late=30)
        paths = [line for line in got if line[:2] == ["order", "1"]]
        self.assertEqual([line[5] for line in paths], ["2", "1"])

    def test_look_at_a_unit(self):
        # The menu then offers the cockpit as its fifth entry.
        got = self.fly("wait 3\npad start\npad dpdown\npad dpdown\npad dpdown\npad a\nwait 20\nkey P\npad dpright\npad dpright\n"
                       "pad leftstick\nwait 20\nkey Pause\n" + 4 * "key Down\n" + "key Return\n"
                       "wait 20\nquit\nwait 3\nquit\n")
        self.assertEqual([line[:3] for line in got if line[0] == "order"],
                         [["order", "4", "7"], ["order", "5", "0"]])

    def test_take_over(self):
        # Not the own aircraft (5) and no enemy (7).
        got = self.fly("wait 3\nkey Alt+T\nwait 20\nkey P\nkey T\nkey Tab\nkey Tab\nkey T\nwait 3\n"
                       "key Tab\nkey Tab\nwait 3\npad rightstick\nwait 20\nquit\nwait 3\nquit\n")
        self.assertEqual([line[:3] for line in got if line[0] == "order"], [["order", "7", "6"]])
        self.assertIn(["map", "0"], got)

    def test_picture_of_the_selected_unit(self):
        # Every selection turns the view; leaving the map turns it back.
        got = self.fly("wait 3\nkey Alt+T\nwait 20\nkey Tab\nwait 20\nkey Tab\nwait 20\n"
                       "key Tab\nwait 20\nkey Tab\nwait 20\nkey Escape\nwait 20\n"
                       "quit\nwait 3\nquit\n")
        orders = [line[1:3] for line in got if line[0] == "order"]
        self.assertEqual(orders, [["4", "6"], ["4", "7"], ["5", "0"], ["4", "6"], ["5", "0"]])

    def test_double_click_on_the_picture_goes_there(self):
        start = "wait 3\nkey Alt+T\nwait 20\nkey Tab\nwait 20\n"
        end = "wait 20\nprint end\nquit\nwait 3\nquit\n"
        for clicks, orders in (
                ("click 800 700\n", [["4", "6"], ["5", "0"]]),    # nothing until the end
                ("click 800 700\nclick 800 700\n", [["4", "6"], ["4", "6"]]),
                # Moved away, the old place is map again. A drag is no click.
                ("drag 800 700 200 200\nclick 800 700\nclick 800 700\n", [["4", "6"], ["5", "0"]]),
                ("drag 800 700 200 200\nclick 200 200\n", [["4", "6"], ["5", "0"]]),
                ("drag 800 700 200 200\nclick 200 200\nclick 200 200\n",
                 [["4", "6"], ["4", "6"]])):
            with self.subTest(clicks=clicks):
                got = self.fly(start + clicks + end)
                self.assertEqual([line[1:3] for line in got if line[0] == "order"], orders)

    def test_enemies_cannot_be_edited(self):
        got = self.fly("wait 3\nkey Alt+T\nwait 20\nkey P\nkey Tab\nkey Tab\nkey Delete\nkey A\nkey N\n"
                       "wait 5\nkey Escape\nwait 5\nquit\nwait 3\nquit\n")
        self.assertEqual([line for line in got if line[0] == "order"], [])

    def test_escape_opens_the_map(self):
        # The game does not get the key, or it would open its own map.
        for key in ("key Escape", "pad back"):
            with self.subTest(key=key):
                got = self.fly(f"wait 3\n{key}\nwait 20\nkey Escape\nwait 5\nquit\n")
                self.assertEqual(got, [["map", "1"], ["map", "0"]])

    def test_escape_in_an_arena_opens_the_menu(self):
        # They have no map. Continue is the menu's first entry.
        got = self.fly("wait 3\nkey Escape\nwait 5\nkey Return\nwait 3\nkey Escape\nwait 3\n"
                       "key Escape\nwait 3\nquit\n", mission=17)
        self.assertEqual(got, [])

    def test_restart_and_end(self):
        opened, closed = ["map", "1"], ["map", "0"]
        # Asks first; anything else takes that back.
        got = self.fly("wait 3\nkey Escape\nwait 20\nkey Q\nkey G\nkey Q\nkey R\nwait 3\nkey R\n"
                       "wait 9\nkey Escape\nwait 20\nkey Q\nwait 2\nkey Q\nwait 9\nkey Return\nwait 9\n")
        self.assertEqual(got, 2 * [opened, closed])

    def test_result(self):
        with tempfile.TemporaryDirectory() as name:
            shots = []
            for result in (0, 1, -1):
                shot = Path(name) / "shot.bmp"
                self.fly(f"wait 3\nkey Escape\nwait 20\nkey P\nwait 9\nsnapshot {shot}\nwait 2\n"
                         "quit\nwait 3\nquit\n", result=result)
                shots.append(shot.read_bytes())
            self.assertEqual(len(set(shots)), 3)

    def test_goals(self):
        # Airstrike: the runway, then also the three ammo dumps.
        with tempfile.TemporaryDirectory() as name:
            shots = []
            for dead in ((0, 0), (1, 0), (1, 3)):
                shot = Path(name) / "shot.bmp"
                goals = (1, 1 - dead[0], 3 - dead[1], 0, 0, 0, *dead, 0, 0, 0, 0)
                self.fly(f"wait 3\nkey Escape\nwait 20\nkey P\nwait 9\nsnapshot {shot}\nwait 2\n"
                         "quit\nwait 3\nquit\n", goals=goals)
                shots.append(shot.read_bytes())
            self.assertEqual(len(set(shots)), 3)

    def test_ending_while_the_map_is_open(self):
        self.fly("wait 3\nkey Alt+T\nwait 20\nkey Pause\nwait 3\nkey Escape\nwait 5\nquit\n"
                 "wait 3\nquit\n")

    def test_debrief_screen(self):
        with tempfile.TemporaryDirectory() as name:
            shots = []
            for result, dead in ((0, (1, 1)), (1, (1, 3)), (-1, (0, 0))):
                shot = Path(name) / "shot.bmp"
                goals = (1, 1 - dead[0], 3 - dead[1], 0, 0, 0, *dead, 0, 0, 0, 0)
                self.fly(f"wait 3\nkey Escape\nwait 20\nkey Q\nwait 2\nkey Q\nwait 9\n"
                         f"snapshot {shot}\nwait 2\nkey Return\nwait 3\n",
                         result=result, goals=goals)
                shots.append(shot.read_bytes())
            self.assertEqual(len(set(shots)), 3)


if __name__ == "__main__":
    unittest.main()
