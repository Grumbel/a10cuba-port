# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later

"""Save and load the state of a mission, with a stand-in for the runner that
forks like src/pe32_native.c, and with the real game if it is there."""

import os
from pathlib import Path
import shutil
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

SAVE = "key Pause\nkey Down\nkey Return\n"
LOAD = "key Pause\nkey Down\nkey Down\nkey Return\n"

RUNNER_SCRIPT = """
import os, select, signal, socket, struct, sys, time
signal.signal(signal.SIGCHLD, signal.SIG_IGN)
wake = socket.socket(fileno=7)
log = os.open({log!r}, os.O_WRONLY | os.O_APPEND)
def note(*what): os.write(log, (" ".join(map(str, what)) + "\\n").encode())
def send(*words, more=b""):
    data = struct.pack("<%dI" % len(words), *words) + more
    while data: data = data[os.write(3, data):]
note("start", os.getpid())
frame, value = 0, 0
while True:
    frame += 1
    while select.select([4], [], [], 0)[0]:
        data = os.read(4, 16)
        if not data: sys.exit()
        kind, a, b, c = struct.unpack("<4I", data)
        if kind == 1 and b == 1 and a == ord("G"): value += 1; note("value", value)
        if kind == 1 and b == 1 and a == ord("X"): note("exit"); os._exit(0)
        if kind == 9 and a == 4:
            loaded = 0
            while True:
                copy = os.fork()
                if copy:
                    send(0xa10f0006, loaded, copy)
                    break
                while True:
                    number = wake.recv(4, socket.MSG_PEEK)
                    if not number: os._exit(0)
                    if struct.unpack("<I", number)[0] == os.getpid(): break
                    time.sleep(0.01)
                wake.recv(4)
                loaded = os.getpid()
                try:
                    while os.read(4, 4096): pass
                except BlockingIOError: pass
                note("loaded", value)
    send(0xa10f0001, 640, 480, more=bytes(1024 + 640 * 480))
"""


@unittest.skipUnless(HOST.is_file(), "requires SDL host")
class SavestateTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="a10 state ")
        self.addCleanup(directory.cleanup)
        self.tmp = Path(directory.name)

    def run_host(self, script, *args, driver="software"):
        (self.tmp / "script").write_text(script)
        result = subprocess.run(
            [HOST, "--no-menu", "--mission", "1", "--config-dir", self.tmp / "config",
             "--script", self.tmp / "script", *args],
            env=dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
                     SDL_RENDER_DRIVER=driver),
            capture_output=True, text=True, check=False, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr)

    def fly(self, script):
        log, runner = self.tmp / "log", self.tmp / "runner"
        log.write_text("")
        runner.write_text(f"#!{sys.executable}\n" + RUNNER_SCRIPT.format(log=str(log)))
        runner.chmod(0o755)
        self.run_host(script, "--no-qemu", "--runner", runner)
        lines = [line.split() for line in log.read_text().splitlines()]
        # Nothing may outlive the host, not even a saved copy.
        found = [p for p in Path("/proc").glob("[0-9]*/cmdline")
                 if str(runner).encode() in self.read(p)]
        self.assertEqual(found, [])
        return [" ".join(line) for line in lines if line[0] != "start"]

    @staticmethod
    def read(path):
        try:
            return path.read_bytes()
        except OSError:
            return b""

    def test_load_again_and_again(self):
        got = self.fly("wait 3\nkey G\nkey Alt+S\nwait 8\nkey G\nkey G\nkey Alt+L\nwait 8\nkey G\n"
                       "wait 3\nkey Alt+L\nwait 8\nkey G\nkey Alt+S\nwait 8\nkey G\nkey Alt+L\n"
                       "wait 8\nquit\n")
        self.assertEqual(got, ["value 1", "value 2", "value 3", "loaded 1", "value 2",
                               "loaded 1", "value 2", "value 3", "loaded 2"])

    def test_menu(self):
        # Two states, the older one loaded, replaced and loaded again.
        got = self.fly("wait 3\n" + SAVE + "key Return\nwait 8\nkey G\n" +
                       SAVE + "key Return\nwait 8\nkey G\n" +
                       LOAD + "key Down\nkey Return\nwait 8\nkey G\nkey G\nkey G\n" +
                       SAVE + "key Down\nkey Down\nkey Return\nkey Return\nwait 8\nkey G\n" +
                       LOAD + "key Return\nwait 8\n" + LOAD + "key Down\nkey Return\nwait 8\n"
                       "quit\n")
        self.assertEqual(got, ["value 1", "value 2", "loaded 0", "value 1", "value 2", "value 3",
                               "value 4", "loaded 3", "loaded 1"])

    def test_quick_save_has_its_own_place(self):
        # It does not replace the other state and is not offered for replacement.
        got = self.fly("wait 3\n" + SAVE + "key Return\nwait 8\nkey G\nkey Alt+S\nwait 8\n"
                       "key G\nkey Alt+S\nwait 8\nkey G\n" + LOAD +
                       "key Down\nkey Return\nwait 8\nkey Alt+L\nwait 8\n" + LOAD +
                       "key Up\nkey Return\nwait 8\nquit\n")
        self.assertEqual(got, ["value 1", "value 2", "value 3", "loaded 0", "loaded 2", "loaded 0"])

    def test_delete(self):
        # Once does nothing. The second state is then the only one.
        got = self.fly("wait 3\n" + SAVE + "key Return\nwait 8\nkey G\n" + SAVE +
                       "key Return\nwait 8\n" + LOAD + "key Delete\nkey Down\nkey Delete\n"
                       "key Delete\nkey Return\nwait 8\n" + LOAD + "key Delete\nkey Delete\n"
                       "key Return\nkey Escape\nkey Escape\nwait 3\nkey G\nwait 3\nquit\n")
        self.assertEqual(got, ["value 1", "loaded 1", "value 2"])

    def test_nothing_to_load(self):
        self.assertEqual(self.fly("wait 3\nkey Alt+L\nwait 3\nkey G\nwait 3\nquit\n"), ["value 1"])

    def test_end_of_the_game_is_noticed(self):
        # The copy keeps the pipes open.
        self.assertEqual(self.fly("wait 3\nkey Alt+S\nwait 8\nkey X\nwait 9999\n"), ["exit"])

    @unittest.skipUnless(RUNNER.is_file() and shutil.which("qemu-i386") and
                         (GAME / "A10Sim.dll").is_file(), "requires the runner and the game")
    def test_real_game(self):
        shots = [self.tmp / name for name in ("saved.bmp", "later.bmp", "loaded.bmp")]
        view = "keydown 3\nwait 10\nkeyup 3\nwait 30\n"
        self.run_host(f"wait 30\nkey Alt+S\nwait 150\nsnapshot {shots[0]}\nwait 2\n{view}"
                      f"snapshot {shots[1]}\nwait 2\nkey Alt+L\nwait 150\nsnapshot {shots[2]}\n"
                      "wait 2\nquit\n", "--game-dir", GAME, "--runner", RUNNER, "--screen",
                      "640x480", "--original")
        saved, later, loaded = (shot.read_bytes()[54:] for shot in shots)

        def differ(a, b):
            return sum(x != y for x, y in zip(a, b)) / len(a)
        self.assertGreater(differ(saved, later), 0.3)
        self.assertLess(differ(saved, loaded), 0.1)


if __name__ == "__main__":
    unittest.main()
