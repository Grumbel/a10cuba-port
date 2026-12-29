# A-10 Attack! (Mac)

Findings from the Mac archives in the workspace directory `mac/`. Game data
and the extracted files stay out of Git.

**Status:** the Mac game has not run yet, in any emulator. The databases
can be converted and viewed. Everything below about behaviour comes from the
files and the 1995 manual, not from a running game.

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

It is the Tactical Map (manual section 3, PDF pages 35 to 53). The mission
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
contains Quit. The class library's `CA10AttackData_Save` handlers are still
in 1.1, so saving looks unfinished; that code has not been disassembled.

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
vertices in its nearest LOD against 928 in Cuba. Whether Cuba's engine can
load a converted theater is untested; the missions also need their code
objects.

## Emulation options

| Emulator | Needs | Notes |
|---|---|---|
| [Executor 2000](https://github.com/autc04/executor) | nothing from Apple | Reimplements Mac OS, 68k and PowerPC. Not in nixpkgs (`executor` there is a Python library); its flake builds from source. Compatibility with this game is unknown |
| Basilisk II (`nixpkgs#basiliskii`) | 68k Mac ROM and System 7 | The conventional choice for this game |
| QEMU `mac99` or `g3beige` | Mac OS installation disc | Uses OpenBIOS, no Mac ROM |
| QEMU `q800` | Quadra 800 ROM and Mac OS | |

## Running it in Basilisk II

```sh
nix run .#a10attack-basilisk -- --rom /path/to/mac.rom
```

Run it from the port directory. The first run copies the System 7.0.1 image
from `../AppleMacintoshSystem701.zip`, unpacks `../mac/a10_attack.sit` onto a
40 MB HFS disk with both forks intact, and keeps a copy of the ROM. Later
runs need no arguments. `--system` and `--game` select other sources, and
`--prepare` stops before the emulator starts.

Disks, settings and parameter RAM live in XDG state under
`a10attack-basilisk/`, the ROM in XDG data under the same name. Pilots and
scores are saved on the disk images; existing images are never rebuilt. The
settings are a 68030 Mac IIci with an FPU, 32 MB of memory and a 640 by 480,
256 colour screen. A IIci ROM is 512 KB and starts with `368CADFE`.

**Tested so far:** the disks build, and the forks, types and creators read
back identical. Basilisk starts and rejects a blank test ROM. Booting System
7 and starting the game are untested because no Mac ROM was available.
