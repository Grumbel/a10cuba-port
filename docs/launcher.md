# Native launcher notes

`nix run .` opens the start screen (`src/start_menu.c`). It lists A-10 Cuba!
and the Mac theaters with their missions and briefings, and starts a mission
directly or through the [Tactical Map](tactical-map.md). It is the only mission
list: End Mission in the game leads back to it, with the mission still selected.

Above each briefing stand what wins the mission and what loses it ("To win",
"Lost if"). They follow the simulator's [victory tests](live-map.md#victory-tests)
(`mission_goals_describe` in `src/mission_goals.c`), which the live map also
counts during a flight.

When the player ends a mission from the live map or the menu, a debriefing
screen (`src/debrief.c`) shows whether the mission was won, lost, or incomplete,
the flight time, and the state of each goal and loss condition before returning
to the start screen (or flying the mission again with `R`). The runner sends a
goal-only `LIVE_REPORT` periodically during flight so these counts are current
even if the live map was never opened.

"Weapons" (`W`, LB on a gamepad) opens the game's weapons screen for the
selected mission. Without a choice a mission flies with its own file from
`LoadOuts`, a mission of a theater with that of the Cuba mission at the same
place. Choices are kept per mission until the program ends
(`src/loadout.c`), also for "Restart the mission".

"Save" keeps up to eight sets of weapons for use in any mission, in place of the
file dialogs of the original. They are listed below the stations and named
after what they have most of. `1` to `8`, a click, or Enter (A) on one takes it;
"Delete" has to be pressed twice. The fuel stays that of the mission. They are in
the file `loadouts` in `~/.local/share/a10cuba` (`--user-data-dir`), one line of
11 weapon ids each.

"Replays" lists the last flights ([recordings](recordings.md)). `Enter` (A) shows
one, `K` (LB) keeps it when others are flown, `Del` (Y), pressed twice, deletes
it.

## One program

`scripts/a10cuba.sh` imports and finds game files, then replaces itself with
`a10-sdl-host`. Everything after that happens in one process with one window:

| Part | Files |
|---|---|
| Options, and the way from screen to screen | `src/sdl_host.c` |
| Window, [menu](menu.md), headset, sound, scripts | `src/app.c`, `src/menu.c` |
| Start screen, map, weapons | `src/start_menu.c`, `src/mission_planner.c`, `src/ui_screens.c` |
| A flight: the i386 runner as a child process | `src/flight.c` |
| Game directories for theaters and plans | `src/game_files.c` |

The screens get events and show pictures through `src/app_hooks.h`. There
`app.c` adds the menu, full screen and the headset, so they work everywhere.
The end of a mission leads back to the start screen. A flight for a theater or
a plan uses a hard-linked copy of the game directory with its own databases (`flown-THEATER`, `planned`, and
`planned-THEATER` in XDG data). The installed game is never written to.

`--script FILE` plays input for tests; `src/app.c` lists the commands.

## Game files

Each game needs one file, once:

| Game | File |
|---|---|
| A-10 Cuba! | CD image, such as `A-10 Cuba! (1996)(Activision).iso`, or a folder with `A10Cuba.exe` |
| Germany, Red Flag, Quick Start | `a10_attack.sit` (A-10 Attack! 1.1 or 1.5), or a folder with the unpacked game. A-10 Cuba! is needed as well |

Drop the file on the window, press "Add game file" or use `--import FILE`.
The current folder, its parent, `../mac`, `data/disc` and `~/Downloads` are
searched for files with such names while a game is missing. `tools/a10import.py` does
the unpacking and explains what is wrong with a file it cannot use.

## Options

`--mission`, `--plan` and `--theater` skip the start screen.

- `--plan` opens the [Tactical Map](tactical-map.md) first.
- `--theater NAME` flies `germany`, `redflag` or `quickstart` from the
  [Mac game](mac-attack.md#flying-the-theaters-in-the-native-port).
- `--mission N` picks list entry N (1-16: Training 1-4, then Missions 01-12,
  so 5 is Airstrike and 16 is Canyon Run). 17-20 are the [network arenas](arenas.md), flown alone.
- Native screens use bitmaps extracted from the exe by
  `tools/extract_ui_assets.py` (done once by the launcher into
  `a10cuba-native/ui` in XDG data). `--ui-dir DIR` (env `A10_CUBA_UI_DIR`)
  selects them. `--ui-snapshot FILE` saves the first native frame as BMP and exits.
- Protocol: the runner writes a frame header with magic `0xa10f0002`
  `{screen, arg}`. Screen 3 is the game's in-flight map: the host answers with
  input record type 7 `{7, 3, 1}`, which closes it, and opens the Tactical Map.
  Screen 1 is the game's mission list: the mission is over, and the host
  ends the runner instead of answering.
  `--ui-demo SCREEN --mission N` runs screen 2 (weapons) without the game.
- The host passes the weapons as `--loadout W,...,FUEL`: the global weapon ids
  of the 11 stations and the fuel. The runner writes them into the object at
  `0x461d50` of the exe when it picks the mission. The original weapons dialog
  sets the same object, and the simulator reads it.
- With `--sync-gamepad`, request 0 uses the same protocol without showing a
  screen. The host samples the sticks and sends axis records (type 4)
  before replying with `{7, 0, present, 0}`. Each mission starts with a
  fresh [flight device check](gamepad.md), including after a runner restart.
- Keyboard input: DirectDraw's `SetCooperativeLevel` window is treated as the
  active, focused application window (`WM_ACTIVATEAPP`, `WM_ACTIVATE`,
  `WM_SETFOCUS` are posted to it) and receives all key and mouse messages,
  with PC scan codes in `lParam`. Before this the game stayed "inactive"
  behind the auto-accepted dialogs and ignored input.

## Playing several missions

A10Sim.dll cannot build a second simulation in the same process: after End
Mission the old view still lists destroyed entities and the next activation
uses manager objects that are not initialised yet (SIGSEGV at DLL offset
0x3d6a2). Each mission therefore gets a new runner, also "Restart the mission"
in the menu.
