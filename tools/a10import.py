#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Ingo Ruhnke
# SPDX-License-Identifier: GPL-3.0-or-later
"""Find and unpack the game files of A-10 Cuba! and A-10 Attack!.

Takes any of these, in any combination:

  A-10 Cuba! (Windows)   the CD image (.iso), or a folder with its files
  A-10 Attack! (Mac)     a10_attack.sit, or a folder with Germany, Training
                         and Quickstart

    python3 -I tools/a10import.py --data DIRECTORY FILE...
    python3 -I tools/a10import.py --data DIRECTORY --find DIRECTORY...

DIRECTORY receives game/ (Cuba), ui/ (its bitmaps) and theaters/NAME/ (the
converted Mac missions with their titles and briefings).
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import a10mac  # noqa: E402

CUBA_FILES = ('A10Cuba.exe', 'A10Sim.dll', 'Missions/CubaModels.db',
              'Missions/CubaTerrain.db')
# Container name -> (directory, title)
THEATERS = {'germany': ('germany', 'Germany'),
            'redflag': ('redflag', 'Red Flag'),
            'qs': ('quickstart', 'Quick Start')}
CUBA_HELP = ('A-10 Cuba! needs its CD: an image such as '
             '"A-10 Cuba! (1996)(Activision).iso", or the folder with '
             'A10Cuba.exe.')
MAC_HELP = ('The Mac missions need the installed game A-10 Attack! 1.1 or '
            '1.5: a10_attack.sit, or the folder with the files Germany, '
            'Training and Quickstart.')


class Refusal(Exception):
    """A message for the person who chose the file."""


def say(text):
    print(text, flush=True)


def installed(data):
    """Names of the games that are ready."""
    names = []
    if all(os.path.isfile(os.path.join(data, 'game', f)) for f in CUBA_FILES):
        names.append('cuba')
    for folder, _ in THEATERS.values():
        if all(os.path.isfile(os.path.join(data, 'theaters', folder, f))
               for f in ('CubaModels.db', 'CubaTerrain.db', 'titles.txt')):
            names.append(folder)
    return names


def replace(source, target):
    """Move a finished directory into place."""
    os.makedirs(os.path.dirname(target), exist_ok=True)
    old = target + '.old'
    shutil.rmtree(old, ignore_errors=True)
    if os.path.lexists(target):
        os.rename(target, old)
    os.rename(source, target)
    shutil.rmtree(old, ignore_errors=True)


def find_cuba(folder):
    for base in (folder, os.path.join(folder, 'A-10Cuba')):
        if os.path.isfile(os.path.join(base, CUBA_FILES[0])):
            return base
    return None


def import_cuba(folder, data, work):
    missing = [f for f in CUBA_FILES
               if not os.path.isfile(os.path.join(folder, f))]
    if missing:
        raise Refusal('%s is incomplete: %s is missing. %s'
                           % (folder, ', '.join(missing), CUBA_HELP))
    say('Copying A-10 Cuba! ...')
    target = os.path.join(work, 'game')
    shutil.copytree(folder, target)
    for base, folders, files in os.walk(target):
        for name in folders + files:
            path = os.path.join(base, name)
            os.chmod(path, os.stat(path).st_mode | 0o200)
    os.chmod(target, 0o755)
    replace(target, os.path.join(data, 'game'))
    tool = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        'extract_ui_assets.py')
    result = subprocess.run(
        [sys.executable, tool, os.path.join(data, 'game', CUBA_FILES[0]),
         '--out', os.path.join(data, 'ui')], capture_output=True, text=True)
    if result.returncode:
        say('Could not read the menu bitmaps: ' + result.stderr.strip())
    say('A-10 Cuba! is ready.')


def resources(data):
    """{(type, id): bytes} of an AppleDouble or bare resource fork."""
    if data[:4] == b'\0\5\x16\7':
        count = struct.unpack_from('>H', data, 24)[0]
        for i in range(count):
            kind, start, size = struct.unpack_from('>3I', data, 26 + 12 * i)
            if kind == 2:
                data = data[start:start + size]
                break
        else:
            return {}
    if len(data) < 16:
        return {}
    data_off, map_off = struct.unpack_from('>2I', data)
    types = map_off + struct.unpack_from('>H', data, map_off + 24)[0]
    found = {}
    for i in range((struct.unpack_from('>H', data, types)[0] + 1) & 0xffff):
        kind, count, refs = struct.unpack_from('>4sHH', data,
                                               types + 2 + 8 * i)
        for j in range(count + 1):
            number, _, at = struct.unpack_from('>hHI', data,
                                               types + refs + 12 * j)
            at = data_off + (at & 0xffffff)
            size = struct.unpack_from('>I', data, at)[0]
            found[kind, number] = data[at + 4:at + 4 + size]
    return found


def plain(raw):
    """Mac text in the characters SDL's built-in font has."""
    text = raw.decode('mac_roman').replace('\r\n', '\n').replace('\r', '\n')
    for mac, simple in (('\u2018', "'"), ('\u2019', "'"), ('\u201c', '"'),
                        ('\u201d', '"'), ('\u2013', '-'), ('\u2014', '-'),
                        ('\u2026', '...'), ('\t', ' ')):
        text = text.replace(mac, simple)
    return ''.join(c for c in text
                   if c == '\n' or ' ' <= c <= '~' or '\u00a1' <= c <= '\u00ff')


def import_theater(path, data, work):
    """Convert one theater file. Returns its directory name."""
    with open(path, 'rb') as f:
        name, _, entries = a10mac.read_container(f.read())
    if name not in THEATERS:
        raise Refusal('%s is a part of A-10 Attack! without missions '
                      '("%s"). %s'
                      % (os.path.basename(path), name, MAC_HELP))
    folder, title = THEATERS[name]
    target = tempfile.mkdtemp(prefix=folder, dir=work)
    os.chmod(target, 0o755)
    missions = []
    for entry in entries:
        if entry.kind != a10mac.DB_MAGIC:
            continue
        converted, _ = a10mac.convert_database(entry.data)
        if entry.name.startswith('terrain'):
            output = 'CubaTerrain.db'
        else:
            output = 'CubaModels.db'
            missions = a10mac.mission_names(converted)
            converted = a10mac.adapt_missions(converted)
        with open(os.path.join(target, output), 'wb') as f:
            f.write(converted)
    if not missions or len(os.listdir(target)) != 2:
        raise Refusal('%s has no missions and terrain. %s'
                           % (path, MAC_HELP))
    texts = {}
    for fork in (path + '.rsrc', os.path.join(path, '..namedfork', 'rsrc')):
        try:
            with open(fork, 'rb') as f:
                texts = resources(f.read())
            break
        except (OSError, struct.error):
            continue
    titles = []
    for i in range(len(missions)):
        raw = texts.get((b'STR ', 1000 + i), b'')
        titles.append(plain(raw[1:1 + raw[0]]).replace('\n', ' ')
                      if raw else '%s %d' % (title, i + 1))
        briefing = plain(texts.get((b'Bref', 1000 + i), b'')).strip()
        if briefing:
            with open(os.path.join(target, 'briefing%d.txt' % (i + 1)), 'w',
                      encoding='utf-8') as f:
                f.write(briefing + '\n')
    with open(os.path.join(target, 'titles.txt'), 'w', encoding='utf-8') as f:
        f.write(''.join(t + '\n' for t in titles))
    replace(target, os.path.join(data, 'theaters', folder))
    say('%s is ready: %d missions.' % (title, len(missions)))
    return folder


def magic(path):
    with open(path, 'rb') as f:
        return f.read(4)


def is_theater(path):
    """The simulator and a PowerPC helper file have the same format."""
    with open(path, 'rb') as f:
        head = f.read(0x28)
    return (head[:4] == struct.pack('>I', a10mac.CONTAINER_MAGIC)
            and head[8:].split(b'\0')[0].decode('mac_roman') in THEATERS)


def find_theaters(folder):
    found = []
    for base, folders, files in os.walk(folder):
        folders.sort()
        for name in sorted(files):
            path = os.path.join(base, name)
            if os.path.isfile(path) and is_theater(path):
                found.append(path)
    return found


def run(*command):
    try:
        return subprocess.run(command, stdin=subprocess.DEVNULL,
                              capture_output=True, text=True, errors='replace')
    except FileNotFoundError:
        raise Refusal('The program "%s" is missing. "nix run .#a10cuba" '
                           'brings it along.' % command[0]) from None


def import_folder(folder, data, work, label=None):
    label = label or folder
    done = []
    cuba = find_cuba(folder)
    if cuba:
        import_cuba(cuba, data, work)
        done.append('cuba')
    else:
        for path in find_theaters(folder):
            done.append(import_theater(path, data, work))
    if not done:
        names = [f for _, _, files in os.walk(folder) for f in files]
        if any(re.search('attack.*(updat|patch)', f, re.I) for f in names):
            raise Refusal('%s is only an update for A-10 Attack!, '
                          'without the missions.\n\n%s' % (label, MAC_HELP))
        raise Refusal('No game files in %s.\n\n%s\n\n%s'
                           % (label, CUBA_HELP, MAC_HELP))
    return done


def import_path(path, data, work):
    """Import whatever PATH is. Returns the names of the games it held."""
    label = os.path.basename(os.path.normpath(path))
    if os.path.isdir(path):
        return import_folder(path, data, work)
    if not os.path.isfile(path):
        raise Refusal('File not found: %s' % path)
    head = magic(path)
    if head == struct.pack('>I', a10mac.CONTAINER_MAGIC):
        return [import_theater(path, data, work)]
    if head == b'Joy!':
        raise Refusal('%s is program code for PowerPC Macs. Use the file '
                           'without "PPC" in its name.' % label)
    if label.lower() == 'a10cuba.exe':
        return import_folder(os.path.dirname(os.path.abspath(path)), data,
                             work)
    unpacked = tempfile.mkdtemp(prefix='unpacked', dir=work)
    say('Unpacking %s ...' % label)
    if head in (b'SIT!', b'Stuf') or label.lower().endswith(
            ('.sit', '.sea', '.hqx', '.bin', '.cpt')):
        run('unar', '-q', '-k', 'visible', '-o', unpacked, path)
    else:
        # The CD also has films and installers; take only the game.
        run('7z', 'x', '-y', '-o' + unpacked, '--', path, 'A-10Cuba/*')
        if not find_cuba(unpacked):
            if os.path.getsize(path) > 800 << 20:
                raise Refusal('%s is not one of the games.\n\n%s\n\n%s'
                                   % (label, CUBA_HELP, MAC_HELP))
            run('7z', 'x', '-y', '-o' + unpacked, '--', path)
    return import_folder(unpacked, data, work, label)


def candidates(folders, have):
    """Likely game files in FOLDERS, without looking into subfolders."""
    cuba, mac = [], []
    for folder in folders:
        if 'cuba' not in have and find_cuba(folder):
            cuba.append(folder)
        try:
            names = sorted(os.listdir(folder))
        except OSError:
            continue
        for name in names:
            path = os.path.join(folder, name)
            if re.search(r'a-?_?10.*cuba.*\.iso$', name, re.I):
                cuba.append(path)
            elif (re.search(r'a-?_?10.*attack.*\.sit$', name, re.I)
                  and not re.search('updat|patch', name, re.I)):
                mac.append(path)
    mac.sort(key=lambda p: '1.1' in os.path.basename(p))  # 1.5 first
    return cuba[:1] if 'cuba' not in have else [], mac


def find_games(folders, data, work):
    """Import what is still missing. Returns the names of new games."""
    have = installed(data)
    cuba, mac = candidates(folders, have)
    done = []
    for path in cuba:
        say('Found %s' % path)
        done += import_path(path, data, work)
    for path in mac:
        if all(folder in have + done for folder, _ in THEATERS.values()):
            break
        say('Found %s' % path)
        done += import_path(path, data, work)
    return done


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    parser.add_argument('files', nargs='*', metavar='FILE')
    parser.add_argument('--data', required=True, metavar='DIRECTORY')
    parser.add_argument('--find', action='store_true',
                        help='look for the games in the folders FILE...')
    parser.add_argument('--names', metavar='OUT',
                        help='write the names of the imported games to OUT')
    args = parser.parse_args()
    os.makedirs(args.data, exist_ok=True)
    done, status = [], 0
    with tempfile.TemporaryDirectory(prefix='.import.', dir=args.data) as work:
        for path in [None] if args.find else args.files:
            try:
                done += (find_games(args.files, args.data, work) if args.find
                         else import_path(path, args.data, work))
            except Refusal as err:
                say(str(err))
                status = 1
            except (OSError, ValueError, struct.error) as err:
                say('Cannot read %s: %s' % (path or 'the game files', err))
                status = 1
    if args.names:
        with open(args.names, 'w', encoding='utf-8') as f:
            f.write(''.join(name + '\n' for name in done))
    return status


if __name__ == '__main__':
    sys.exit(main())
