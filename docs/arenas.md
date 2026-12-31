# Network arenas, flown alone

A-10 Cuba! has four arenas for network games. The port starts them for one
player: "Network arenas" on the start screen, the end of the mission list, or
`--mission 17` to `20`.

| Entry | Arena | Mission group in `CubaNetModels.db` |
|---|---|---|
| 17 | Mesa Madness | `net14` |
| 18 | Blown Away | `net15` |
| 19 | Pillar Fight | `net16` |
| 20 | Space Hogs | `net17` |

There are no opponents and there is no goal. No network session is started;
DirectPlay remains a stub. "Restart the mission" gives a new aircraft.

## How the game starts them

`A10Cuba.exe` has two functions that start a flight:

- `0x41c0a0` for the mission list. It turns the row into a mission number and
  loads `CubaModels.db` and `CubaTerrain.db`, or the training databases for
  mission numbers from 18.
- `0x414450` for a network game. The mission number is the arena + 14, the
  databases are `CubaNetModels.db` and `CubaNetTerrain.db`.

Both go on with `0x41a070`. `src/pe32_arena.c` changes three constants of the
first function in memory, so that row 4 (Airstrike) starts an arena: the
mission number and the string ids of the databases. Choosing a mission puts
them back. The files of the game are not changed.

The databases hold no player's aircraft, only twelve `start` markers per
arena. The scenario in `A10Sim.dll` creates the aircraft itself
(`0x1002d680`), three quarters of a second into the flight, at a marker chosen
at random. For that it asks the exe for two things, which exist only in a
network session and otherwise crash it:

| Address | Answer |
|---|---|
| `0x417510` | number of the player at this computer |
| `0x4174e0` | first digit of that player's name |

The port answers 1 to both. The flag for a network game (`+0x198` of the
simulator's `siminfo`) stays off.

## Limits

- The weapons are those of Airstrike unless changed in the weapons screen.
- The Tactical Map is not offered: the arenas have no flight paths, and the
  live map showed neither terrain nor aircraft.
- The low gravity that the game's help promises for Space Hogs has not been
  measured.
