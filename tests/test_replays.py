# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later

"""Record flights and show them again, with a stand-in for the runner, and with
the real game if it is there."""

import os
from pathlib import Path
import re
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
RUNNER = Path(os.environ.get("A10_PE32_NATIVE_BIN", ROOT / "build/a10-pe32-native")).resolve()
GAME = Path(os.environ.get("A10_CUBA_DATA_DIR", ROOT / "data/disc/A-10Cuba"))
sys.path[:0] = [str(ROOT / "tools")]
import a10import  # noqa: E402

# Flies 10 steps for each picture and logs one entry for each step.
RUNNER_SCRIPT = """
import os, select, struct, sys
args = sys.argv[1:]
log = open({log!r}, "a")
def note(*what): print(*what, file=log, flush=True)
def send(*words, more=b""):
    data = struct.pack("<%dI" % len(words), *words) + more
    while data: data = data[os.write(3, data):]
note("mission", args[args.index("--mission") + 1],
     args[args.index("--loadout") + 1] if "--loadout" in args else "-",
     "record" if "--record" in args else "",
     args[args.index("--screen") + 1])
if "--replay-fd" in args:
    data = os.fdopen(int(args[args.index("--replay-fd") + 1]), "rb").read()
    note("replay", len(data) // 20, *struct.unpack_from("<5I", data, len(data) - 20))
step, paused = 0, 0
while True:
    while select.select([4], [], [], 0.01 if paused else 0)[0]:
        data = os.read(4, 16)
        if not data: sys.exit()
        kind, a, b, c = struct.unpack("<4I", data)
        if kind == 9 and a == 6: note("speed", b)
        if kind == 9 and a == 1:
            note("pause", b)
            paused = b
        if kind == 1: note("key", a, b)
    if paused: continue
    send(0xa10f0001, 640, 480, more=bytes(1024 + 640 * 480))
    rows = b"".join(struct.pack("<5I", step + i + 1, 32, step + i + 1, 0, 0) for i in range(10))
    if "--record" in args: send(0xa10f0009, 10, 0, step + 10, step, 1, more=rows)
    elif "--replay-fd" in args: send(0xa10f0009, 0, 0, step + 10, 0, 0)
    step += 10
"""


@unittest.skipUnless(HOST.is_file(), "requires SDL host")
class ReplayTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="a10 replay ")
        self.addCleanup(directory.cleanup)
        self.tmp = Path(directory.name)
        self.data = self.tmp / "data"
        (self.data / "game/Missions").mkdir(parents=True)
        for name in a10import.CUBA_FILES:
            (self.data / "game" / name).write_text("original")
        self.replays = self.tmp / "own/replays"

    def run_host(self, script, *args, runner=None, game=None, timeout=60):
        """Returns what the stand-in noted."""
        log, stand_in = self.tmp / "log", self.tmp / "runner"
        log.write_text("")
        stand_in.write_text(f"#!{sys.executable}\n" + RUNNER_SCRIPT.format(log=str(log)))
        stand_in.chmod(0o755)
        (self.tmp / "script").write_text(script)
        result = subprocess.run(
            [HOST, "--data", self.data, "--game-dir", game or self.data / "game",
             "--importer", ROOT / "tools/a10import.py", "--no-qemu", "--runner", runner or stand_in,
             "--config-dir", self.tmp / "config", "--user-data-dir", self.tmp / "own",
             "--script", self.tmp / "script", *args],
            env=dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
                     SDL_RENDER_DRIVER="software"),
            capture_output=True, text=True, check=False, timeout=timeout)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.stderr = result.stderr
        return log.read_text().splitlines()

    def files(self):
        return sorted(p.name for p in self.replays.glob("*")) if self.replays.exists() else []

    def make(self, name, title="Flight", when=1000, words=((1, 32, 1, 0, 0),), extra="",
             screen="screen 640x480\n", steps=100):
        self.replays.mkdir(parents=True, exist_ok=True)
        path = self.replays / f"{name}.a10replay"
        path.write_bytes(f"A-10 Cuba replay 1\ntitle {title}\nmission 3\nwhen {when}\n"
                         f"steps {steps}\n{screen}{extra}\n".encode()
                         + b"".join(struct.pack("<5I", *w) for w in words))
        return path

    def test_record_and_watch(self):
        self.run_host("wait 30\nquit\n", "--mission", "6", "--screen", "800x600")
        name, = self.files()
        self.assertRegex(name, r"^\d{8}-\d{6}\.a10replay$")
        head, _, body = (self.replays / name).read_bytes().partition(b"\n\n")
        self.assertIn(b"mission 6\n", head)
        self.assertIn(b"result 1\n", head)
        steps = int(re.search(rb"steps (\d+)", head)[1])
        self.assertEqual(len(body), 20 * steps)
        screen = re.search(rb"screen (\S+)", head)[1].decode()
        # It ends by itself, and is not recorded again.
        got = self.run_host("wait 100\nquit\n", "--replay", self.replays / name)
        self.assertEqual(got[0].split(), ["mission", "6", "-", screen])
        self.assertEqual(got[1], f"replay {steps} {steps} 32 {steps} 0 0")
        self.assertEqual(self.files(), [name])

    def test_gamepad(self):
        """The layers of a gamepad reach the game as keys."""
        got = self.run_host("plug\nwait 5\npad y\npaddown leftshoulder\npad a\npaddown rightshoulder\n"
                            "pad back\nwait 60\npadup rightshoulder\npadup leftshoulder\n"
                            "axis lefttrigger 1\nwait 2\naxis lefttrigger 0\nwait 2\n"
                            "axis righty -1\nwait 2\naxis righty 0\nwait 5\nquit\n",
                            "--mission", "6")
        keys = [tuple(map(int, line.split()[1:])) for line in got if line.startswith("key")]
        self.assertEqual(keys, [(0x4d, 1), (0x4d, 0), (0x41, 1), (0x41, 0), (0x12, 1), (0x45, 1),
                                (0x45, 0), (0x12, 0), (0x20, 1), (0x20, 0), (0xbb, 1), (0xbb, 0)])

    def test_qemu_if_needed(self):
        """A kernel without 32-bit programs refuses the runner like this file."""
        runner, log = self.tmp / "strange", self.tmp / "log"
        runner.write_text("no program\n")
        runner.chmod(0o755)
        qemu = self.tmp / "bin/qemu-i386"
        qemu.parent.mkdir()
        qemu.write_text(f"#!{sys.executable}\nimport sys\nopen({str(log)!r}, 'w').write(sys.argv[1])\n")
        qemu.chmod(0o755)
        good = self.tmp / "good"
        good.write_text(f"#!{sys.executable}\nimport sys\nopen({str(log)!r}, 'w').write('direct')\n")
        good.chmod(0o755)
        for file, option, expected in ((runner, [], str(runner)), (runner, ["--no-qemu"], ""),
                                       (good, [], "direct"), (good, ["--qemu"], str(good))):
            log.write_text("")
            subprocess.run(
                [HOST, "--game-dir", self.data / "game", "--runner", file, "--mission", "1",
                 "--config-dir", self.tmp / "config", "--max-frames", "1", *option],
                env=dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
                         SDL_RENDER_DRIVER="software", PATH=f"{qemu.parent}:{os.environ['PATH']}"),
                capture_output=True, check=False, timeout=20)
            self.assertEqual(log.read_text(), expected, (file, option))

    def test_short_flights_are_not_kept(self):
        self.run_host("wait 3\nquit\n", "--mission", "6")
        self.assertEqual(self.files(), [])

    def test_controls(self):
        path = self.make("20260101-000000", steps=10**6)
        got = self.run_host("wait 3\nkey Right\nkey Right\nkey Left\nkey Space\nwait 2\nkey Space\n"
                            "key G\nwait 3\nkey Escape\nwait 50\nquit\n", "--replay", path)
        self.assertEqual([x for x in got if x.startswith("speed")], ["speed 2", "speed 4", "speed 2"])
        pauses = [x for x in got if x.startswith("pause")]
        self.assertEqual(pauses[-2:], ["pause 1", "pause 0"])
        self.assertFalse([x for x in got if x.startswith("key")])

    def test_only_the_last_stay(self):
        for i in range(12):
            self.make(f"202601{i + 10}-000000", when=1000 + i)
        self.make("kept-20250101-000000", when=1)
        self.run_host("wait 30\nquit\n", "--mission", "6")
        files = self.files()
        self.assertEqual(len(files), 11)
        self.assertIn("kept-20250101-000000.a10replay", files)
        self.assertNotIn("20260112-000000.a10replay", files)
        self.assertIn("20260113-000000.a10replay", files)

    def test_list(self):
        self.make("20260101-000000", "Older", 1000)
        self.make("20260102-000000", "Newer", 2000, words=((1, 32, 7, 0, 0), (2, 32, 8, 0, 0)),
                  extra="weapons " + ",".join(["0"] * 11) + ",5000\n")
        (self.replays / "20260103-000000.a10replay").write_text("something else")
        self.make("20260104-000000", "No screen", 3000, screen="")
        five = "key Right\n" * 5
        got = self.run_host(five + "wait 2\nkey K\nwait 2\nkey Return\nwait 5\nkey Escape\nwait 5\n"
                            "quit\n")
        self.assertEqual(got[1], "replay 2 2 32 8 0 0")
        self.assertIn("kept-20260102-000000.a10replay", self.files())
        # One press asks; another choice in between takes it back.
        self.run_host(five + "key Delete\nkey Down\nkey Up\nkey Delete\nwait 2\nquit\n")
        self.assertIn("kept-20260102-000000.a10replay", self.files())
        self.run_host(five + "key K\nkey Down\nkey Delete\nkey Delete\nwait 2\nquit\n")
        self.assertEqual(self.files(), ["20260102-000000.a10replay", "20260103-000000.a10replay",
                                        "20260104-000000.a10replay"])

    def test_nothing_to_watch(self):
        self.assertEqual(self.run_host("key Right\n" * 5 + "key Return\nkey K\nkey Delete\n"
                                       "key Delete\nwait 3\nquit\n"), [])

    def test_flight_paths_are_part_of_it(self):
        path = self.make("20260101-000000", extra="planned 1\n")
        Path(f"{path}.db").write_bytes(b"other paths")
        five = "key Right\n" * 5
        self.run_host(five + "key K\nkey Return\nwait 5\nkey Escape\nwait 3\nquit\n")
        self.assertEqual(self.files(), ["kept-20260101-000000.a10replay",
                                        "kept-20260101-000000.a10replay.db"])
        missions = self.data / "replayed/Missions"
        self.assertIn(b"other paths", [p.read_bytes() for p in missions.glob("*.db")])
        self.assertEqual((self.data / "game/Missions/CubaModels.db").read_text(), "original")
        self.run_host(five + "key Delete\nkey Delete\nwait 3\nquit\n")
        self.assertEqual(self.files(), [])

    def test_unusable(self):
        path = self.tmp / "x"
        path.write_text("A-10 Cuba replay 1\ntheater ../..\nmission 1\nsteps 1\nscreen 640x480\n\n")
        self.assertEqual(self.run_host("wait 3\nquit\n", "--replay", path), [])
        self.assertIn("cannot be read", self.stderr)

    @unittest.skipUnless(RUNNER.is_file() and (GAME / "A10Cuba.exe").is_file(),
                         "requires the runner and the game")
    def test_real_game(self):
        """Fly by keys, then see that nothing differs, faster and in a new process."""
        self.run_host("wait 60\nkey A\nkeydown Left\nwait 40\nkeyup Left\nkey Space\nwait 60\n"
                      "keydown Up\nwait 30\nkeyup Up\nwait 60\nquit\n", "--mission", "5",
                      "--original", runner=RUNNER, game=GAME)
        name, = self.files()
        data = (self.replays / name).read_bytes()
        kinds = [w[1] for w in struct.iter_unpack("<5I", data.partition(b"\n\n")[2])]
        self.assertGreater(kinds.count(32), 4)
        self.assertGreater(kinds.count(33), 1)
        self.run_host("wait 5\nkey Right\nkey Right\nkey Right\nwait 300\nquit\n", "--original", "--replay",
                      self.replays / name, runner=RUNNER, game=GAME)
        self.assertNotIn("differs", self.stderr)
        # An input that was not there is noticed.
        head, _, body = data.partition(b"\n\n")
        words = [list(w) for w in struct.iter_unpack("<5I", body)]
        for w in words:
            if w[1] == 33 and w[0] == 200:
                w[2] ^= 1
        other = self.replays / "other"
        other.write_bytes(head + b"\n\n" + b"".join(struct.pack("<5I", *w) for w in words))
        self.run_host("wait 5\nkey Right\nkey Right\nkey Right\nwait 300\nquit\n", "--original", "--replay",
                      other, runner=RUNNER, game=GAME)
        self.assertIn("step 200 differs", self.stderr)


if __name__ == "__main__":
    unittest.main()
