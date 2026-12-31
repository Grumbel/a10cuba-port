# A-10 Attack! (Mac)

Findings from the Mac archives in the workspace directory `mac/`. Game data
and the extracted files stay out of Git.

**Status:** version 1.5 runs in Basilisk II with System 7.5.3 and a Mac IIci
ROM. The menus, the Tactical Map and 3D flight work. See
[Running it in Basilisk II](#running-it-in-basilisk-ii).

## Which files to use

| Archive | Contents |
|---|---|
| `a10_attack.sit` | Installed game, version 1.5: application, three theaters in 68k and PowerPC form, `macsim1.3`, online manual |
| `A-10_Attack_1.1.sit` | Installed game, version 1.1, with joystick files and the training manual text |
| `A-10_Attack_v1.5_Update.sit` | Updater for 1.0, 1.1 and 1.3 to 1.5 |
| `A-_10_Attack_1.1_Update_0.sit` | 1.1 updater and manuals, as self-extracting archives |
| `A-10_Attack_1.5_Patch_FR.img_.sit` | HFS disk image named `A-10 Attack 1.5 Patch` (not examined) |
| `manual-10.pdf` | Scanned user manual, 129 pages without a text layer |

Start with `a10_attack.sit`. Its Read Me says 1.5 needs no serial number and
can fly the missions of the Mac A-10 Cuba! 1.2 (not among these files).
`unar -k visible` keeps the resource forks as AppleDouble `.rsrc` files.

## Runtime requirements

From the application's strings and resources: System 7.0 or later, 32-bit
addressing, a main screen set to 256 colours, and a memory partition of
8,192,000 bytes minimum and 10,240,000 preferred (3,993,600 in version 1.1).
The manual asks for 640 by 480 or larger.

The application itself is 68k code (`CODE` resources, THINK Class Library).
The simulator exists twice: `macsim1.3` plus the plain theater files are 68k
objects that the application links at run time, and the `* PPC` files are
PowerPC shared libraries (`shlb`). A 68k-only emulator is therefore enough
on paper.

## The "campaign editor" is a mission planner

It is the Tactical Map (manual section 3, PDF pages 35 to 53). The port has a
[native version for flight paths](tactical-map.md). The mission
runs live behind it, and the player can:

- add, drag and delete waypoints for any friendly aircraft, up to 20 each,
  and set altitude, speed, terrain following, targets, take-off and landing
  at each one, plus the TACAN/autopilot state;
- set weapons per station and fuel for any A-10, in the loadout window;
- place several pilots, take command of any A-10 with a placed pilot, or
  watch any identified unit;
- filter chits by country and land/sea/air, show radar coverage, measure
  distance and heading.

It does not create units, triggers, objectives or campaigns. Nothing found
so far writes a mission file. The manual describes Open Saved Mission, Save
Mission and Save Mission As, but the File menu of both 1.1 and 1.5 only
contains Quit. The save handlers in 1.1 do nothing. See the
[live map interface](live-map.md) for that, for the way the map and the
simulator interact, and for how much of it Cuba still has.

The edits map onto tokens already known from Cuba: `path`, `V<n>`, `alt`,
`vel`, `takeOff`, `land`, `targets` and the weapon stations. `STR# 7000` in
the application lists `alt TFR vel takeOff targets land`.

Version 1.1 keeps its C++ names in the application, for example
`AddWaypoint__13CWaypointInfoFs`, `BuildWaypoints__8CMapChitFv` and
`SetEditableWaypointPoly__13CWaypointPolyF...`. Use 1.1 to reverse-engineer
the map. `macsim1.3` also carries mangled names (`_followPath__9CAircraft`),
which should help to name functions in Cuba's `A10Sim.dll`.

## Container format (big endian)

Theater files and `macsim1.x` share one container.

| Offset | Type | Meaning |
|---|---|---|
| 0 | u32 | magic `0x98ad3ff2` |
| 4 | u16, u16 | 1, 0 |
| 8 | char[32] | name (`redflag` for Training, `germany`, `qs`) |
| 0x28 | u32 | probably a Mac timestamp |
| 0x2c | u32 | length of the required module name, 0 for the simulator |
| 0x30 | char[] | required module, `macsim1.3` |

Entries follow until the end of the file: u32 type, u32 size including this
header, char[32] name, u32 (probably a timestamp), then the payload at
`+0x2c`.

| Type | Meaning |
|---|---|
| `0x1a4f92ed` | database, the same value as the database magic |
| `0x107` | 68k object with symbols. `macsim1.3` has 120; each mission has its own (`germany0.MACo`) |
| `0x108` | `dummyppc.MACppco` in theaters; one entry in the simulator |

The missions are Germany (8), Training (4) and Quickstart (2). Their titles
and briefings are `STR ` and `Bref` resources from 1000 on.

## Database format

Same scene graph as [Cuba's](mission-format.md), with the same header,
child, symbol, colour and token records in big-endian order. Differences:

- **Node:** the token count is not at `+6`. Everything from Cuba's `+8` on
  starts at `+6`, and the count sits at `+0xe` on a group and `+0x1e` on a
  leaf, just before the property or script pointer.
- **LOD:** vertex count at `+0xc`, vertex pointer `+0xe`, exponent `+0x12`,
  root chains `+0x14`, faces `+0x16`, face pointer `+0x18`.
- **Face:** 14 bytes. Flags, colour and index count are u16, then the u32
  index pointer, then u8 values for the two BSP children, the next face and
  the class.

`tools/a10mac.py` unpacks the databases of a theater into Cuba's layout, so
the existing viewer and exporters read them:

```sh
python3 -I tools/a10mac.py "A-10 Attack!/Germany" -o OUT
nix run .#a10-model-viewer -- OUT/germany.db --group germny0 --terrain OUT/terrainger.db
```

All six databases of version 1.5 convert with every byte accounted for, and
`tools/a10export.py` reports no gaps in the results. The Mac A-10 has 331
vertices in its nearest LOD against 928 in Cuba.

## Flying the theaters in the native port

Cuba's simulator runs the Mac missions. Start the port and add
`a10_attack.sit` (version 1.1 or 1.5) on the [start screen](launcher.md), or:

```sh
nix run .#a10cuba -- --import a10_attack.sit
nix run .#a10cuba -- --theater germany --mission 3
```

`tools/a10import.py` unpacks the archive, converts the theaters and saves
their titles and briefings in `a10cuba-native/theaters`. It also takes a
folder with the unpacked game or a single theater file, not a `PPC` one.

`--plan` and `--plan-new` work too, with one saved plan per theater. The
launcher flies in `flown-NAME`, a hard-linked copy of the game with the
converted databases; the installed game is not changed.

Three things had to be adapted:

- **The player's aircraft** (`adapt_missions` in `tools/a10mac.py`). Cuba
  seats the player in the first vehicle of a mission. In several Mac missions
  that is a C-5 or An-124, which crashed the simulator or left the view black.
  The converter moves the player's A-10 to the front.
- **Scenarios** (`src/pe32_theater.c`). The time of day, ground colour,
  weather, wind and victory test of a mission are code: one of the
  `*.MACo` objects per mission. They have the same class layout as Cuba's, so
  the runner has them rewritten in C and creates them for groups with a Mac
  name. Cuba's own missions keep their classes.
- **The cockpit shell for the view ahead**, `a10cpito14`, is missing in the Mac
  databases. The runner makes the same single triangle (`src/pe32_theater.c`);
  the [3D cockpit](renderer-vr.md#the-3d-cockpit) depends on it.

Missions are numbered by their titles. Those follow the order of the groups in
the database, not the numbers in the group names; the briefings agree with
the victory tests only that way. Victory tests count mission objects by token
(`tok1`, `tok2`, ...). An object that no longer exists counts as destroyed.

| Mission | Group | Won when | Lost when |
|---|---|---|---|
| Germany 1, Prelude to War | `germny0` | six `tok1` destroyed | |
| 2, Retaliation | `germny1` | the ferry (`tok1`) is destroyed | |
| 3, Docklands | `germny5` | all `tok1` destroyed and a `tok2` A-10 stopped on the airfield | |
| 4, Marauding BMP's | `germny3` | all `tok1` and `tok2` destroyed | a `tok1` vehicle stops |
| 5, Antinov Armada | `germny2` | all five An-124 (`tok1`) destroyed | one of them taxies in |
| 6, Demolition Crew | `germny7` | fewer than three `tok1` and no `tok2` left | the defended buildings are gone |
| 7, Assistance Needed | `germny4` | each remaining `tok3` vehicle is past its fourth waypoint | no `tok1` left, or fewer than two `tok2` |
| 8, Old Man River | `germny6` | two `tok1` tanks have stopped | no `tok1` left |
| Red Flag 1, Take Off | `redflg1` | the A-10 climbs above 200 feet | |
| 2, Landing | `redflg2` | landed (same code as in Cuba) | |
| 3, Air-To-Ground | `redflg0` | one each of `tok1` to `tok5` destroyed | |
| 4, Air-To-Air | `redflg3` | both Mirages destroyed | |
| Quick Start 1 and 2 | `qs0`, `qs1` | no goal | |

All 14 missions start and show the cockpit with the right light and ground.
The tests of Germany 2, 4 to 8 and Red Flag 1 and 4 gave the expected result
when the objects were marked destroyed, or the aircraft raised, in the running
game. Germany 1 and 3 and Red Flag 2 and 3 have not been seen to end, and no
mission has been played through.

Not carried over: a flag that Red Flag sets for the loadout check
(`loadoutOk`) of the Mac simulator, Mac sounds and maps. The in-flight map
shows the briefing instead, and the weapons screen offers the loadout of the
Cuba mission at the same place in the list.

## Emulation options

| Emulator | Needs | Notes |
|---|---|---|
| [Executor 2000](https://github.com/autc04/executor) | nothing from Apple | Reimplements Mac OS, 68k and PowerPC. Not in nixpkgs (`executor` there is a Python library); its flake builds from source. Compatibility with this game is unknown |
| Basilisk II (`nixpkgs#basiliskii`) | 68k Mac ROM and System 7 | Works, see below |
| QEMU `mac99` or `g3beige` | Mac OS installation disc | Uses OpenBIOS, no Mac ROM |
| QEMU `q800` | Quadra 800 ROM and Mac OS | |

## Running it in Basilisk II

```sh
nix run .#a10attack-basilisk
```

The first run needs a startup disk and a ROM, and must start in the port
directory to find `../mac/a10_attack.sit` (or pass `--game`):

```sh
nix run .#a10attack-basilisk -- --system system.img --rom "368CADFE - Mac IIci.ROM"
```

It unpacks the game onto a 40 MB HFS disk with both forks intact and keeps
copies of the startup disk and ROM. `--prepare` stops before the emulator
starts. Disks, settings and parameter RAM live in XDG state under
`a10attack-basilisk/`, the ROM in XDG data under the same name. Existing
images are never rebuilt. The settings are a 68030 Mac IIci with an FPU, 32 MB
of memory and an 800 by 600 screen; edit `prefs` there to change them. Basilisk
II runs inside gamescope so the window can be resized while preserving the
screen aspect ratio (`Super+F` toggles fullscreen, `Super+N` toggles nearest-
neighbor scaling).
The Mac's "Unix" disk is the `shared` directory next to it. Without an
explicit `extfs` line Basilisk would share the whole host file system.

In the Mac, open the `A-10 Attack` disk, the folder, then `A-10 Attack! 1.5`.
On the first start let it switch to 256 colours. Shut down with Special >
Shut Down so the disks stay consistent.

**Keys:** Alt is Command and Super is Option. In flight the mouse is the
stick, `=` starts the engines and raises the throttle, `-` lowers it, and
`1`, `2`, `3` select cockpit, panel and chase view. The keypad `+` did not
work as throttle. To add waypoints, choose New Waypoints from the arrow in a
chit's corner, pick the waypoint tool, click the first waypoint, then click
the map with Super held.

### Making the startup disk

The Internet Archive image `System7_0_1.img` does not work: it is a "Minimal"
installation whose only model patches are for the Mac Plus. System 7.5.3 is
still on Apple's server, under
`https://download.info.apple.com/Apple_Support_Area/Apple_Software_Updates/English-North_American/Macintosh/`:

- `System/Older_System/System_7.5_Version_7.5.3/System_7.5.3_01of19.smi.bin`,
  then `02of19.part.bin` to `19of19.part.bin`
- `Utilities/Network_Access_Disk_7.5.sea.bin`, a boot floppy for any Mac

1. Unpack the floppy with `unar` and drop the first 84 bytes of
   `Network Access.image` (a Disk Copy 4.2 header).
2. Create a 40 MB HFS image with `hformat` and copy the 19 parts onto it with
   `hcopy -m`. Create an empty 200 MB one for the installation.
3. Boot Basilisk from the floppy (`floppy` in the preferences) with both
   disks attached. Open part 1, accept Apple's license, start Install System
   Software, use Switch Disk to select the empty disk, and install.
4. Shut down and pass the installed image to `--system`.

**Tested:** booting, the title and mission screens, the live map of "Prelude
to War", adding waypoints to an A-10, the external view of that aircraft, and
a Quick Start take-off. **Not tested:** sound, joysticks, saving pilots,
completing a mission, the loadout window and version 1.1.
