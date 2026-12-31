<!-- SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com> -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Demos and recordings (`.dmo`, `.rec`)

A demo is neither a video nor an AI pilot. It is a log of a person's input that
the game feeds back into a normal mission. `.rec` and `.dmo` are the same
format. The port does not use them yet.

## The original's functions

Read from the disassembly; the menu button and the hidden keys were not tried.

- Main menu, "Demo": plays a `.dmo`. `0x412170` takes the mission number from
  the digits in the file name (from 18: training databases). The four files on
  the disc, `A-` to `D-DropZone04.dmo`, belong to mission number 4, "5 Drop
  Zone", which is `--mission 9` of the runner (`0x41c0d0` maps rows to numbers).
- Mission list, hidden: hold Ctrl+Alt while a mission starts to record it, or
  Ctrl+Shift to play a recording. A file dialog asks for the name.
- All three call `0x41a070(this, play, path)`; without a path nothing is
  recorded. `Esc` during recording or playback ends the mission without the map.

## Format

Little-endian, no padding:

| Size | Content |
| --- | --- |
| 4 | `0x01000000` |
| 4 | `timeGetTime()` at the start; no effect on the replay was seen |
| 1 | input device: 1 keyboard, 2 mouse, 3 and 4 joystick |
| 16 each | records |
| 4 | 0, the end |

A record is the tick (from 1) and the 12 bytes of input state from then on
(`0x407b10`). It is written only when the input changes. Bytes 2 and 3 are the
stick, signed; byte 1 is set by the trigger; byte 10 is a virtual key and byte 11
is 1 for down and 0 for up.

## Does a replay stay in sync?

Tried with a changed copy of the runner that traced a hash of number, side,
position, heading and speed of every unit in each tick:

- A flight of mission 2 recorded through the SDL host (keys, stick, trigger),
  then replayed at 3 and 10 times the speed: all 590 ticks equal.
- Demos B and C, two runs each, B also at another speed: equal.

The simulation counts ticks, not time, and showed no other source of chance.

## What the file lacks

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
