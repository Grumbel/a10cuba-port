import binascii
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import macbinary  # noqa: E402

FINDER = b'APPLATEN' + b'\x21\x40' + bytes(22)


def appledouble(resources):
    offset = 26 + 24
    return (struct.pack('>II16xH', macbinary.APPLEDOUBLE_MAGIC, 0x20000, 2) +
            struct.pack('>III', 9, offset, 32) +
            struct.pack('>III', 2, offset + 32, len(resources)) +
            FINDER + resources)


class MacBinaryTest(unittest.TestCase):
    def test_both_forks(self):
        with tempfile.TemporaryDirectory() as tmp:
            source, out = Path(tmp, 'in'), Path(tmp, 'out')
            source.mkdir()
            (source / 'Game').write_bytes(b'data')
            (source / 'Game.rsrc').write_bytes(appledouble(b'r' * 200))
            (source / 'App.rsrc').write_bytes(appledouble(b'code'))
            (source / 'Icon\r.rsrc').write_bytes(appledouble(b'icon'))
            self.assertEqual(macbinary.convert_directory(source, out),
                             ['App', 'Game'])
            packed = (out / 'Game.bin').read_bytes()
        self.assertEqual(packed[1:6], b'\4Game')
        self.assertEqual(packed[65:73], b'APPLATEN')
        self.assertEqual((packed[73], packed[101]), (0x20, 0x40))
        self.assertEqual(struct.unpack_from('>II', packed, 83), (4, 200))
        self.assertEqual(packed[128:132], b'data')
        self.assertEqual(packed[256:456], b'r' * 200)
        self.assertEqual(len(packed) % 128, 0)
        self.assertEqual(struct.unpack_from('>H', packed, 124)[0],
                         binascii.crc_hqx(packed[:124], 0))

    def test_rejects_bad_input(self):
        with self.assertRaises(ValueError):
            macbinary.read_appledouble(b'x' * 40)
        with self.assertRaises(ValueError):
            macbinary.read_appledouble(appledouble(b'abc')[:-1])
        with self.assertRaises(ValueError):
            macbinary.pack('n' * 32, b'')


class LauncherTest(unittest.TestCase):
    def run_launcher(self, tmp, *args):
        env = dict(os.environ, HOME=tmp, XDG_STATE_HOME=tmp + '/state',
                   XDG_DATA_HOME=tmp + '/data')
        return subprocess.run([str(ROOT / 'scripts/a10attack-basilisk.sh'),
                               *args], cwd=tmp, env=env, text=True,
                              capture_output=True)

    def test_arguments_and_rom(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertIn('--rom', self.run_launcher(tmp, '--help').stdout)
            self.assertEqual(self.run_launcher(tmp, '--rom').returncode, 2)
            missing = self.run_launcher(tmp)
            self.assertEqual(missing.returncode, 1)
            self.assertIn('--system', missing.stderr)
            state = Path(tmp, 'state/a10attack-basilisk')
            for name in ('system.img', 'game.img'):
                (state / name).write_bytes(b'existing')
            self.assertIn('--rom FILE', self.run_launcher(tmp).stderr)
            rom = Path(tmp, 'a.rom')
            rom.write_bytes(b'short')
            self.assertIn('Expected a 512 KB',
                          self.run_launcher(tmp, '--rom', str(rom)).stderr)
            rom.write_bytes(bytes(524288))
            result = self.run_launcher(tmp, '--rom', str(rom), '--prepare')
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(
                Path(tmp, 'data/a10attack-basilisk/mac.rom').is_file())
            self.assertEqual((state / 'game.img').read_bytes(), b'existing')
            self.assertEqual(sorted(p.name for p in state.iterdir()),
                             ['.lock', 'game.img', 'system.img'])

    def test_launches_via_gamescope(self):
        with tempfile.TemporaryDirectory() as tmp:
            state = Path(tmp, 'state/a10attack-basilisk')
            data = Path(tmp, 'data/a10attack-basilisk')
            bin_dir = Path(tmp, 'bin')
            state.mkdir(parents=True)
            data.mkdir(parents=True)
            bin_dir.mkdir()
            (state / 'system.img').write_bytes(b'existing')
            (state / 'game.img').write_bytes(b'existing')
            (data / 'mac.rom').write_bytes(bytes(524288))
            (state / 'prefs').write_text('screen win/1024/768\n')
            stub = bin_dir / 'gamescope'
            out_file = Path(tmp, 'args')
            stub.write_text(
                f'#!/usr/bin/env bash\nprintf "%s\\n" "$@" > {str(out_file)!r}\n')
            stub.chmod(0o755)
            env = dict(os.environ, HOME=tmp, XDG_STATE_HOME=tmp + '/state',
                       XDG_DATA_HOME=tmp + '/data',
                       PATH=f'{bin_dir}:{os.environ["PATH"]}')
            result = subprocess.run(
                [str(ROOT / 'scripts/a10attack-basilisk.sh')],
                cwd=tmp, env=env, text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(out_file.read_text().splitlines(), [
                '-w', '1024', '-h', '768', '-W', '1024', '-H', '768',
                '-S', 'fit', '--',
                'env', f'XDG_CONFIG_HOME={state}/config',
                'BasiliskII', '--config', f'{state}/prefs',
            ])


if __name__ == '__main__':
    unittest.main()
