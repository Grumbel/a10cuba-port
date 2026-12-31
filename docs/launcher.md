# Native launcher notes

`nix run .` opens the start screen (`src/start_menu.c`). It lists A-10 Cuba!
and the Mac theaters with their missions and briefings, and starts a mission
directly or through the [Tactical Map](tactical-map.md).

## One program

`scripts/a10cuba.sh` imports and finds game files, then replaces itself with
`a10-sdl-host`. Everything after that happens in one process with one window:

| Part | Files |
|---|---|
| Options, and the way from screen to screen | `src/sdl_host.c` |
| Window, [menu](menu.md), headset, sound, scripts | `src/app.c`, `src/menu.c` |
| Start screen, map, lists | `src/start_menu.c`, `src/mission_planner.c`, `src/ui_screens.c` |
| A flight: the i386 runner as a child process | `src/flight.c` |
| Game directories for theaters and plans | `src/game_files.c` |

The screens get events and show pictures through `src/app_hooks.h`. There
`app.c` adds the menu, full screen and the headset, so they work everywhere.
Cancel in the mission list and the end of a game lead back to the start
screen. A flight for a theater or a plan uses a hard-linked copy of the game
directory with its own databases (`flown-THEATER`, `planned`, and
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

`--mission`, `--plan`, `--theater`, `--game-dir` and `--no-menu` skip the start
screen.

- `--plan` opens the [Tactical Map](tactical-map.md) first.
- `--theater NAME` flies `germany`, `redflag` or `quickstart` from the
  [Mac game](mac-attack.md#flying-the-theaters-in-the-native-port).
- `--mission N` picks list entry N (1-16: Training 1-4, then Missions 01-12,
  so 5 is Airstrike and 16 is Canyon Run) and skips the mission screen.
  17-20 are the [network arenas](arenas.md), flown alone.
  Without it the runner shows a native mission screen (`src/ui_screens.c`)
  instead of the original dialog; the other menu dialogs are auto-accepted.
- Native screens use bitmaps extracted from the exe by
  `tools/extract_ui_assets.py` (done once by the launcher into
  `a10cuba-native/ui` in XDG data). `--ui-dir DIR` (env `A10_CUBA_UI_DIR`)
  selects them; without it the old auto-accept behaviour is used.
  `--ui-snapshot FILE` saves the first native frame as BMP and exits.
- Protocol: the runner writes a frame header with magic `0xa10f0002`
  `{screen, arg}`; the host runs the screen and answers with input record
  type 7 `{7, screen, value}` (value = list index, -1 cancel, -2 no UI;
  0x100|index = open the weapons screen for that list entry). The weapons
  screen (screen 2) first sends type 7 records `{7, 0x100|station, entry}`
  for the 11 stations, then `{7, 2, 1}` (OK) or `{7, 2, -1}` (cancel).
  `--ui-demo SCREEN --mission N` runs one screen without the game.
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
0x3d6a2). The runner therefore re-executes itself (`/proc/self/exe`, same
arguments plus `--mission N`, same frame/input/audio descriptors) when a
mission is chosen after one has been played. The host keeps its pipes and just
sees the new process's frames. "Restart the mission" in the menu starts a new
runner and answers its weapons and mission lists with the last choice. The weapon loadout screen is shown before the
restart; applying it in flight is still unverified.
