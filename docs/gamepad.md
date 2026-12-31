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

The SDL host (`src/flight.c`) opens the first SDL gamepad and forwards it to
the runner over the input pipe:

- **Joystick API** — WinMM joystick 0 maps left stick X to roll, left
  stick Y to pitch and right stick X to rudder (R). RT and LT are
  joystick buttons 1 and 2.
- **Throttle:** right stick Y holds `=` (up) or `-` (down). The game takes them
  only while the autopilot is off. Num+ and Num- change the TV screen.
- **Keys:** buttons are translated to the keyboard shortcuts from
  `A-10-Cuba-keyboard-shortcuts.md`. LB and RB are shift keys; the layer is
  chosen when a button goes down, so releasing a shift first still releases
  the right key. The table lives in `src/gamepad_map.h` and is tested by
  `tests/test_gamepad_map.c`.

| Button | Base | LB | RB | LB+RB |
| --- | --- | --- | --- | --- |
| A | Return | F | S | F1 |
| B | Space | D | T | F2 |
| X | G | C | H | F3 |
| Y | M | A | B | F4 |
| D-pad up | Up | 1 | F12 | F5 |
| D-pad down | Down | 2 | L | F6 |
| D-pad left | Left | 3 | 9 | F7 |
| D-pad right | Right | 6 | 0 | F8 |
| RT | Num0 (cannon) | `;` (chaff) | E (ECM) | - |
| LT | Tab | `'` (flare) | Tab | - |
| Back | Esc (live map) | J | Backspace | live map |
| Start | [menu](menu.md) | menu | menu | menu |
| Stick clicks | - | - | Z / X | - |

While the headset is on, a click of the right stick without RB recenters it.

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
Mixing advances with presented frames, so audio is chunked per frame. The splash
music is the only sound the game loads before a mission; other sounds were not
exercised from the cockpit yet. DirectPlay is still stubbed.
