# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later

"""Drive the start window and the importer with made-up game files."""

import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
MENU = Path(sys.argv.pop(1) if len(sys.argv) > 1 and "menu" in sys.argv[1]
            else ROOT / "build/a10-start-menu").resolve()
sys.path[:0] = [str(ROOT / "tests"), str(ROOT / "tools")]
import a10import  # noqa: E402
from test_a10mac import build_container, build_theater  # noqa: E402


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

    def menu(self, script, *args):
        if not MENU.exists():
            self.skipTest(f"{MENU} has not been built")
        (self.tmp / "script").write_text(script)
        (self.tmp / "choice").write_text("")
        result = subprocess.run(
            [str(MENU), "--data", str(self.data), "--choice",
             str(self.tmp / "choice"), "--importer",
             str(ROOT / "tools/a10import.py"), "--input",
             str(self.tmp / "script"), *map(str, args)],
            env=dict(os.environ, SDL_VIDEO_DRIVER="dummy",
                     SDL_RENDER_DRIVER="software"),
            capture_output=True, text=True, check=False)
        return result, (self.tmp / "choice").read_text()

    def test_nothing_installed(self):
        result, choice = self.menu("key Return\nkey E\n")
        self.assertEqual((result.returncode, choice), (0, ""), result.stderr)

    def test_add_files_and_choose(self):
        result, choice = self.menu(
            f"drop {self.cuba}\nwait\ndrop {self.theater}\nwait\n"
            "key Right\nkey Down\nkey Down\nkey Return\n")
        self.assertEqual((result.returncode, choice), (10, "germany 3 fly\n"),
                         result.stderr)
        # The first four missions of Cuba cannot be planned.
        result, choice = self.menu("key E\nkey Down\nkey Down\nkey Down\n"
                                   "key E\nkey Down\nkey E\n")
        self.assertEqual((result.returncode, choice), (10, "cuba 5 plan\n"))

    def test_theater_needs_cuba(self):
        result, choice = self.menu(
            f"drop {self.theater}\nwait\nkey Right\nkey Return\n")
        self.assertEqual((result.returncode, choice), (0, ""))

    def test_failed_import_goes_on(self):
        result, choice = self.menu("drop /nonexistent\nwait\nkey Right\n",
                                   "--snapshot", self.tmp / "shot.bmp")
        self.assertEqual((result.returncode, choice), (0, ""))
        self.assertEqual((self.tmp / "shot.bmp").read_bytes()[:2], b"BM")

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
