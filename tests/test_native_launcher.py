# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later

"""Verify the Nix-facing native launcher without Nix or i386 execution."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

# Somebody may touch a real gamepad while the tests run.
os.environ["SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT"] = "0x0001/0x0001"

sys.path.insert(0, os.path.dirname(__file__))
from test_a10mac import build_theater  # noqa: E402


ROOT = Path(__file__).resolve().parents[1]
LAUNCHER = ROOT / "scripts/a10cuba-native.sh"


class NativeLauncherTests(unittest.TestCase):
    def run_launcher(self, *args, **environment):
        env = os.environ.copy()
        env.update(environment)
        return subprocess.run(
            ["sh", str(LAUNCHER), *args],
            cwd=ROOT,
            env=env,
            capture_output=True,
            text=True,
            check=False,
        )

    def test_help_and_shell_syntax(self):
        result = subprocess.run(["sh", "-n", str(LAUNCHER)], check=False)
        self.assertEqual(result.returncode, 0)
        result = self.run_launcher("--help")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("nix run .#a10cuba-native", result.stdout)
        self.assertIn("--link", result.stdout)

    def test_missing_default_data_is_explained(self):
        with tempfile.TemporaryDirectory() as directory:
            result = self.run_launcher(A10_CUBA_DATA_DIR=directory)
        self.assertEqual(result.returncode, 1)
        self.assertIn("original game binaries not found", result.stderr)

    def test_default_data_and_link_option_preserve_spaces(self):
        echo = shutil.which("echo")
        self.assertIsNotNone(echo)
        with tempfile.TemporaryDirectory(prefix="a10 cuba ") as directory:
            data = Path(directory)
            (data / "A10Cuba.exe").touch()
            (data / "A10Sim.dll").touch()
            env = {"A10_CUBA_DATA_DIR": directory, "A10_PE32_NATIVE_BIN": echo}
            expected = f"{data / 'A10Cuba.exe'} {data / 'A10Sim.dll'}"
            result = self.run_launcher(**env)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.strip(), expected)
            result = self.run_launcher("--link", **env)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.strip(), expected + " --link")

    def test_explicit_images_bypass_data_discovery(self):
        echo = shutil.which("echo")
        self.assertIsNotNone(echo)
        result = self.run_launcher(
            "/tmp/custom image.exe", "/tmp/custom dll.dll", "--link",
            A10_CUBA_DATA_DIR="/nonexistent/a10cuba",
            A10_PE32_NATIVE_BIN=echo,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(
            result.stdout.strip(),
            "/tmp/custom image.exe /tmp/custom dll.dll --link",
        )


class GameTests(unittest.TestCase):
    """Set up and start the games, with stand-ins for their files."""

    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="a10 cuba ")
        self.addCleanup(directory.cleanup)
        self.tmp = Path(directory.name)
        self.data = self.tmp / "data/a10cuba-native"
        self.empty = self.tmp / "empty"
        self.empty.mkdir()
        self.disc = self.tmp / "disc/A-10Cuba"
        (self.disc / "Missions").mkdir(parents=True)
        for name in ("A10Cuba.exe", "A10Sim.dll", "Missions/CubaModels.db",
                     "Missions/CubaTerrain.db"):
            (self.disc / name).write_text("original")
            (self.disc / name).chmod(0o444)
        self.theater = self.tmp / "Red Flag"
        self.theater.write_bytes(build_theater(b"redflg", (1, 0)))

    def launch(self, *args, **environment):
        env = dict(os.environ, HOME=str(self.empty),
                   XDG_DATA_HOME=str(self.tmp / "data"),
                   A10_SDL_HOST=shutil.which("echo"), **environment)
        env.pop("A10_CUBA_DATA_DIR", None)
        return subprocess.run(
            ["bash", str(ROOT / "scripts/a10cuba.sh"), *map(str, args)],
            cwd=self.empty, env=env, capture_output=True, text=True,
            check=False)

    def test_missing_games_are_explained(self):
        result = self.launch("--no-menu")
        self.assertEqual(result.returncode, 1)
        self.assertIn("--import", result.stderr)
        self.assertIn(".iso", result.stderr)
        result = self.launch("--import", self.disc.parent, "--theater",
                             "germany")
        self.assertEqual(result.returncode, 1)
        self.assertIn("a10_attack.sit", result.stderr)
        result = self.launch("--import")
        self.assertEqual(result.returncode, 2)
        self.assertIn("needs a value", result.stderr)

    def test_theater_is_passed_on(self):
        result = self.launch("--import", self.disc.parent, "--import",
                             self.theater, "--theater", "red-flag",
                             "--mission", "2")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Red Flag is ready: 2 missions", result.stdout)
        self.assertIn(f"--data {self.data} --game-dir {self.data / 'game'} ",
                      result.stdout)
        self.assertIn("--mission 2 --theater redflag", result.stdout)
        self.assertEqual(
            (self.data / "theaters/redflag/titles.txt").read_text(),
            "Red Flag 1\nRed Flag 2\n")

    def test_start_screen_is_the_default(self):
        result = self.launch()      # the screen itself explains what to add
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("--importer", result.stdout)
        self.assertNotIn("--no-menu", result.stdout)
        result = self.launch("--game-dir", self.disc, "--vr")
        self.assertIn(f"--game-dir {self.disc} ", result.stdout)
        self.assertIn("--vr --no-menu", result.stdout)


if __name__ == "__main__":
    unittest.main()
