<!-- SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com> -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Replays, demos and recordings

## Replays of the port

The host records every flight that is started with `--data` and lasts at least 5
seconds. The start screen lists the last 10 under "Replays", and those that the
player keeps. `--replay FILE` shows one directly.

| Key | Gamepad | During a replay |
| --- | --- | --- |
| Space | A | pause |
| Left, Right | D-pad | speed, 1 to 8 times |
| Esc | B | end |

The views are those of the flight. The game flies the mission again, so sound,
renderer and window can be others than in the flight. The proportions of the 3D
view stay, see below.

### File

`replays/YYYYmmdd-HHMMSS.a10replay` in `~/.local/share/a10cuba`
(`--user-data-dir`), with `kept-` in front if the player keeps it. Lines of text
(`src/replays.c`: mission, weapons, screen, length), an empty line, then entries
of five little-endian words, {step, kind, a, b, c} (`src/replay_log.h`). A flight
with edited paths has a copy of its mission database next to it, `FILE.db`.
Preferences are not in it: the port always flies with the same ones.

### What a flight depends on

The simulator counts steps, 20 in a second, not time. `src/pe32_replay.c` logs
the rest, and gives it back in a replay:

- The 12 bytes of input state (see "Format"), when they change. It replaces the
  poll functions of the devices (`+0x14` of the tables `0x44c730`, `0x44e0b0`
  and `0x44e4e8`) instead of using the original's recorder, which would change
  `Esc` and lose the end of the flight.
- The time at the start, which seeds the random numbers.
- Orders from the live map, and when it is open.
- The width of the 3D view. The game updates what is in view differently, so a
  replay in another shape would soon be another flight.

Two things are kept out of the simulator:

- Drawing used the same random numbers (`0x1006f290`). It has its own now.
- The game compares pointers to objects that are gone with new ones, so the
  addresses of the heap matter. They are the same in every run now
  (`map_heap_pages`).

The log is in the memory of the runner. A saved state thus has the log up to that
moment, and after loading it the flight goes on from there.

The runner sends the log after the picture of each step. If the game crashes in a
step, the input of that step is thus missing: the replay ends before the crash,
and the last key has to be guessed.

Every 100 steps there is a sum over all units. If it is another one in a replay,
the host says that the replay no longer matches. The sum must not use the scan of
the game (`0x10032690`): that finds units by chance and marks them as seen.

### Checks

Random keys, stick, clicks, map orders and window sizes in 5 missions, up to 1500
steps, recorded and replayed with the original and the new renderer in all
combinations: 27 flights of 27 matched at each sum. So did 5 of 2400 to 4400
steps with the original renderer.

With `--vr-sim` a flight was recorded and shown on the monitor, but with too few
steps for a sum. So it is open whether replays match between headset and monitor.

## The original's demos (`.dmo`, `.rec`)

A demo is neither a video nor an AI pilot. It is a log of a person's input that
the game feeds back into a normal mission. `.rec` and `.dmo` are the same
format. The port does not use them.

### Functions

Read from the disassembly; the menu button and the hidden keys were not tried.

- Main menu, "Demo": plays a `.dmo`. `0x412170` takes the mission number from
  the digits in the file name (from 18: training databases). The four files on
  the disc, `A-` to `D-DropZone04.dmo`, belong to mission number 4, "5 Drop
  Zone", which is `--mission 9` of the runner (`0x41c0d0` maps rows to numbers).
- Mission list, hidden: hold Ctrl+Alt while a mission starts to record it, or
  Ctrl+Shift to play a recording. A file dialog asks for the name.
- All three call `0x41a070(this, play, path)`; without a path nothing is
  recorded. `Esc` during recording or playback ends the mission without the map.

### Format

Little-endian, no padding:

| Size | Content |
| --- | --- |
| 4 | `0x01000000` |
| 4 | `timeGetTime()` at the start, the seed of the random numbers |
| 1 | input device: 1 keyboard, 2 mouse, 3 and 4 joystick |
| 16 each | records |
| 4 | 0, the end |

A record is the tick (from 1) and the 12 bytes of input state from then on
(`0x407b10`). It is written only when the input changes. Bytes 2 and 3 are the
stick, signed; byte 1 is set by the trigger; byte 10 is a virtual key and byte 11
is 1 for down and 0 for up.

### Does a demo stay in sync?

Tried with a changed copy of the runner that traced a hash of number, side,
position, heading and speed of every unit in each tick:

- A flight of mission 2 recorded through the SDL host (keys, stick, trigger),
  then replayed at 3 and 10 times the speed: all 590 ticks equal.
- Demos B and C, two runs each, B also at another speed: equal.

This was at one window size. The causes of differences above apply to demos too.

### What the file lacks

- Mission, weapons and preferences. Other weapons or another setting of "Easy
  Weapon Hits", "Unlimited Rounds" or "Indestructible Aircraft" give another
  flight. Demo B loses its aircraft near tick 1800 to 1940 of 2389 except with
  "Indestructible Aircraft". Which settings Parsoft used is not known.
- An end: playback stops at the last change of the input. A last record that
  repeats the state at the final tick solves this.
- Anything that does not pass through the input device: the port's live map
  orders, triple speed and loading a saved state.

A bug to avoid: with device 3 or 4 and no joystick, the game builds a second
device, which reads 4 bytes of the file again. Playback then ends at tick 1. The
host makes the runner prefer device 3, so its recordings need a 1 in that byte
when no joystick is present.
