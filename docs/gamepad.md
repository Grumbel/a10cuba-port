# Gamepad and joystick

**Connect the gamepad before starting a mission.** With `nix run .` you
can connect it on the start screen. With `--mission N`, connect it before
launching. Check the terminal for `Flight controls: joystick 0` and the
SDL device name, or `Flight controls: mouse`. If you connect a pad after
the game has picked the mouse, start a new mission to change devices.
The D-pad sends arrow keys, so cockpit views work with either flight device.

The original Windows main menu has **Preferences → Controls → Joystick**
(dialog 193, control 1126), a device list and a calibration button. The
native launcher skips that menu and selects the device automatically.

## Mapping

LB and RB are shift keys. What a button does is chosen when it goes down, so
letting go of LB or RB first changes nothing.

| Button | Alone | LB: aircraft and HUD | RB: weapons and views | LB+RB: rare or final |
| --- | --- | --- | --- | --- |
| A | lock a target, release a weapon | autopilot | cannon rate | MFD off |
| B | drop the lock | SAS | chaff | radar/barometric altitude |
| X | next target in the HUD | TACAN | flare | HUD frame |
| Y | master arm | ECM | next release mode | **jettison all stores** |
| RT | cannon | right fire extinguisher | zoom in | - |
| LT | brakes, while held | left fire extinguisher | zoom out | - |
| D-pad up | next HUD mode | elevator trim up | RWR hand-off | clock 30 minutes on |
| D-pad down | landing gear | elevator trim down | next waypoint | clock 30 minutes back |
| D-pad left | flaps down | rudder trim left | previous station | MFD damage |
| D-pad right | flaps up | rudder trim right | next station | MFD TV |
| Right stick up, down | throttle | HUD brighter, darker | look | look |
| Right stick left, right | rudder | HUD mode | look | look |
| Left stick click | - | cockpit lights | cockpit view | center the trim |
| Right stick click | recenter the headset | HUD color | rear view | - |
| Back | [live map](tactical-map.md#during-a-mission) | panel on or off | no station | **eject** |
| Start | [menu](menu.md) | menu | menu | menu |

- **Next view:** hold RB and briefly tap LB (or the other way around): cockpit, panel,
  chase, friendly, enemy, tower, weapon.
- **Zoom:** goes on while the trigger is held in views from outside. In the cockpit
  each press doubles or halves the picture on the TV.
- **Help:** while LB or RB is held for a moment, the flight shows what each
  button does with it, with the symbols of the connected gamepad (Xbox,
  PlayStation or Nintendo). "Help while LB or RB is held" under Controls in the
  [menu](menu.md) turns it off (`gamepad-help = 0` in the config file). It is
  in the upper corners of the window, clear of the instruments and as large as
  the panels around the menu, and in the headset to the upper left and right
  (`src/panels.c`).
- The left stick is pitch and roll.
- **Stick sensitivity:** under Controls in the [menu](menu.md), 100% (the default),
  80%, 60%, 40% or 20% (`gamepad-sensitivity` in the config file). It is how
  strongly pitch, roll and rudder react around the centre, for finer aim. A stick
  pushed all the way still gives full deflection. Throttle and looking around
  do not depend on it.
- The right stick keeps what it does until it returns to the centre. Pressing
  RB during a turn does not let go of throttle and rudder.
- Trim and HUD brightness repeat while held.
- "Next station" selects a single station and leaves out empty ones. The
  game's keys F1 to F11 switch stations on and off one by one.
- "Next release mode" goes through single, pairs, ripple single and ripple
  pairs. The jettison mode, which drops weapons unarmed, is only on the
  keyboard (`R`, `M`, `J`), as are the count and interval of a ripple.

- **Messages:** the flight briefly shows what has changed: trim, gun rate,
  chaff and flares left, release mode, count and interval, master arm,
  autopilot, SAS, TACAN, ECM, gear, flaps, HUD mode, altimeter and MFD. They
  come from the aircraft (`src/pe32_status.c`, `src/status_notice.c`), so the
  keyboard and the switches in the cockpit show them, too.

The table is in `src/gamepad_map.h`, the layers and sequences are in
`src/pad_keys.c`; `tests/test_gamepad_map.c` tests both.

## What the game gets

The SDL host (`src/flight.c`) opens the first SDL gamepad and forwards it to
the runner over the input pipe:

- **Joystick API** — WinMM joystick 0 has left stick X as roll, left stick Y
  as pitch and right stick X as rudder (R). It has no buttons: the game
  takes button 1 for the cannon and 2 to 4 for Return, which would act in every
  layer.
- **Throttle:** right stick Y holds `=` (up) or `-` (down). The game takes them
  only while the autopilot is off.
- **Keys:** everything else becomes keys of the
  [keyboard](../A-10-Cuba-keyboard-shortcuts.md).

The game keeps one key event for each step of its simulation, the last one. It
asks for Shift and Alt when it handles a key, not when the key was pressed. So
`pad_keys.c` sends its key events at least 50 ms apart. Without that a short
press is lost, and Alt+E (eject) becomes E (ECM).

These keys need Alt: `E` eject, `J` jettison all (ignored without), `C` HUD
color, `H` HUD frame, `I` panel. Shift turns `[` `]` into rudder trim, up and
down into zoom, and `N` back. Found in `A10Sim.dll` at `0x1007d430`,
`0x100552f0`, `0x1000f976` and `0x10032b74`; the sequences with `R` are
matched at `0x100334d0`.

## Other screens

In menus and lists the D-pad or left stick chooses, A selects and B goes back.
On the Tactical Map the left stick moves a pointer, A clicks and drags, Y adds
a waypoint, X deletes it, LB and RB change the mission, the right stick pans,
the triggers zoom at the pointer, the D-pad selects units (left, right) and
waypoints (up, down) and B leaves. During a mission LB pauses, RB changes the
speed, a click of the left stick looks at the unit and one of the right stick
takes it over.

Keyboard and mouse events are also posted as `WM_KEYDOWN`, `WM_KEYUP`,
`WM_CHAR` and mouse messages to the focus window, besides updating
`GetAsyncKeyState`.

## How the game picks the flight device

The EXE reads `HKCU\Software\Parsoft\A-10 Cuba\Preferences\Devices`
before the mission list. With an input pipe the runner seeds `Device=3`
and `Joystick=0`. The selection routine at `0x41a070` constructs joystick
input for device 3 and checks it at `0x41f4e0`. When both `joyGetPosEx`
and `joyGetPos` return `JOYERR_UNPLUGGED`, it switches to mouse input.

The SDL host passes `--sync-gamepad` to the runner. During
`joyGetDevCapsA` the runner requests current stick positions and presence
from SDL over the [host protocol](launcher.md). This covers events consumed
by native menus and a new runner starting with an empty input pipe.
The game polls positions about every 100 ms at `0x41f1b0`. Its constructor
at `0x41eec0` binds a Z axis to throttle if advertised, so the virtual
device reports only X, Y and R. Throttle stays on the keys `=` and `-`.

## Registry and sound files

The game finds its sounds through
`HKCU\AppEvents\Schemes\Apps\A10Cuba\<event>\.Current`. The runner now has an
in-memory registry (`src/pe32_sys.c`) seeded from `share/sound-events.txt`
(via `scripts/gen-sound-events.sh` -> `src/pe32_sound_events.h`) with values
like `Media\EngineA-10.wav`. Changes made by the game last only for the
session.

## Audio

`src/pe32_dsound.c` mixes the game's DirectSound buffers in software (volume,
pan, frequency, looping, play positions) to stereo S16 at 44100 Hz. The runner
mixes for the wall-clock time elapsed since the previous presented frame and
writes the PCM to the non-blocking `--audio-fd` pipe; the host feeds it to an
SDL audio stream (no audio device just means silence). The mixer is tested by
`tests/test_pe32_dsound.c` (run under qemu-i386 via `tests/run_dsound_test.sh`).
The game has 64 sound channels. To put a new sound on a channel it releases the
old buffer without stopping it (`0x418010`), so the last `Release` silences the
buffer and gives back its memory; otherwise a looping sound would never end.
Mixing advances with presented frames, so audio is chunked per frame. The splash
music is the only sound the game loads before a mission; other sounds were not
exercised from the cockpit yet. DirectPlay is still stubbed.
