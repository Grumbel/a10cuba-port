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


class TheaterTests(unittest.TestCase):
    """--theater of the main launcher, with stand-ins for the game."""

    def run_launcher(self, tmp, *args):
        game = tmp / "game"
        if not game.exists():
            (game / "Missions").mkdir(parents=True)
            for name in ("A10Cuba.exe", "A10Sim.dll", "Missions/CubaModels.db",
                         "Missions/CubaTerrain.db"):
                (game / name).write_text("original")
        env = dict(os.environ, XDG_DATA_HOME=str(tmp / "data"),
                   A10_SDL_HOST=shutil.which("echo"))
        return subprocess.run(
            ["bash", str(ROOT / "scripts/a10cuba.sh"), "--game-dir", str(game),
             "--theater", *args],
            cwd=ROOT, env=env, capture_output=True, text=True, check=False)

    def test_theater_gets_its_own_game_directory(self):
        with tempfile.TemporaryDirectory(prefix="a10 cuba ") as directory:
            tmp = Path(directory)
            source = tmp / "Red Flag"
            source.write_bytes(build_theater(b"redflg", (1, 0)))
            result = self.run_launcher(tmp, str(source), "--mission", "2")
            self.assertEqual(result.returncode, 0, result.stderr)
            target = tmp / "data/a10cuba-native/theater-red_flag"
            self.assertIn(f"--game-dir {target} ", result.stdout)
            self.assertIn("--mission 6", result.stdout)
            self.assertIn(b"redflg0",
                          (target / "Missions/CubaModels.db").read_bytes())
            self.assertEqual(
                (tmp / "game/Missions/CubaModels.db").read_text(), "original")
            result = self.run_launcher(tmp, str(source), "--mission", "3")
            self.assertEqual(result.returncode, 2)
            self.assertIn("missions 1 to 2", result.stderr)

    def test_other_files_are_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            result = self.run_launcher(tmp, str(tmp / "missing"))
            self.assertEqual(result.returncode, 1)
            self.assertIn("Theater file not found", result.stderr)
            result = self.run_launcher(tmp, str(tmp / "game/A10Cuba.exe"))
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("not an A-10 Attack! container", result.stderr)
            self.assertEqual(
                list((tmp / "data/a10cuba-native").glob(".theater*")), [])


if __name__ == "__main__":
    unittest.main()
