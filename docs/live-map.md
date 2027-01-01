# Live map interface of the simulator

How the Mac Tactical Map talks to its simulator, and what of it exists in
Cuba's `A10Sim.dll`. Short answer: nearly all of it. The port's
[live map](tactical-map.md#during-a-mission) uses it: `src/pe32_map.c` in the
runner carries out orders between two frames and reports the units,
`src/live_map.h` is the protocol, `src/live_plan.c` turns reports into a plan.

Sources: the symbols in the Mac `macsim1.3` (`WayInfo.MACo`, `SimInfo.MACo`,
`Path.MACo`, `CScenario.MACo`) and application 1.1, compared with the
disassembly of the DLL. "Tried" means called in a running mission 1 (Training:
Takeoff) of the native port, from a throw-away build of the runner.

## Named records

Application and simulator run in one process and share records found by name
(`0x10033820`). The map changes the running simulation only through function
pointers in them. All are `cdecl`. A unit is a 32-bit number (`ordinal`).

**`wayinfo`** (pointer at `0x100be62c`). The caller writes the unit to `+0x14`
first. Mac and Cuba have the same offsets.

| Slot | Mac name | Cuba | Tried |
|---|---|---|---|
| `+0x18` | `okToEdit()` friendly aircraft | `0x10032f00` | yes |
| `+0x1c` | `okToTacan()` | `0x10032f60` | |
| `+0x20` | `getParameters(Parameters **)` returns the count | `0x10032fc0` | yes |
| `+0x24` | `setParameters(Parameters *, count)` | `0x10033040` | yes |
| `+0x28` | `getWaypoints(Point3DL **, long *current)` returns the count; current is 1-based | `0x10033140` | yes |
| `+0x2c` | `setWaypoints(Point3DL *, current, count)` copies the points | `0x100331c0` | yes |
| `+0x30` | `nextWaypoint()` | `0x10033290` | yes |
| `+0x34` | `initialPoint(Point3DL *)` position or runway end | `0x100332d0` | |
| `+0x38` | `setTacan(on)` follow the path; creates a missing pilot | `0x10033330` | yes |
| `+0x3c` | `getTacan()` | `0x100333f0` | yes |
| `+0x40` | set by the application: `TacanChanged(unit, waypoint)` | called at `0x10007f7f` | |

**`siminfo`** (pointer at `0x100b11cc`). Cuba's offset is the Mac's plus `0x46`.

| Cuba | Mac name | Tried |
|---|---|---|
| `+0x4a` | word: speed, 0 paused, 1 normal, 2 triple | 2 |
| `+0x11e`, `+0x122` | `newPerson()`, `deletePerson(person)` | new |
| `+0x126`, `+0x12a` | `haunt(user, person)`, `exorcise(person)` | haunt |
| `+0x12e`, `+0x132` | `okToVisit(unit)`, `okToEmbark(unit)` | yes |
| `+0x136`, `+0x13a` | `visit(user, unit)`, `unvisit(user)` | yes |
| `+0x13e`, `+0x142` | `isFriendly(unit)`, `hasDriver(unit)` | yes |
| `+0x146` to `+0x14e` | `newUser`, `deleteUser`, `configUser` | |
| `+0x152`, `+0x156` | `embark(person, unit)`, `disembark(person)` | embark |

The local person's number is at `0x100c32a8`, `0x10074cd0` finds a person, and
its user is at `+0xe`.

**`mapinfo`** (pointer at `0x100c3348`): the application sets `+0x14`
`chit(ChitDope *, name)` and `+0x18` `chitDeleted(unit)`. `scanChits`
(`0x10032690`) calls them for every unit known to the player's side. `ChitDope`
has 62 bytes: `+4` unit, `+8` name (for `SIM_GetName`), `+0xa` side, `+0xc`
rotation, `+0x20` position (z negated), `+0x2c` speed in knots, `+0x30`
driver, `+0x34` heading, `+0x36` radar range.

`SIM_ProcessEvent(1, 0, 0, 0)` advances the simulation and scans the chits
without drawing: the map mode. `(0, 1, surface, pitch)` draws a flight frame.
Cuba's EXE still has both calls and a list of chits, which its map uses. It has
no caller for the `wayinfo` functions.

**`Parameters`** are the commands of a path as they are in the mission database:
`{u16 symbol, u16 arguments, i32 argument[]}`, with `V1`, `V2`, ... before the
commands of each waypoint. Symbols are offsets into the database's table, which
the simulator extends with names of its own (size at `+0x404` of the pointer at
`0x100b1ab8`). `0x100be3f0` holds the symbols of `V1` to `V50`, also those that
the database lacks. A waypoint's commands apply when it is reached. After the
last one the current waypoint is 0 and the autopilot is off.

## Results in a running mission

- `scanChits` listed all A-10s and F-16s with positions, speed and heading; in
  mission 5 also enemies, which `okToEdit` refuses.
- An A-10 in the air got three new waypoints. It turned round, flew to each and
  switched its autopilot off after the last. Without the change it went on
  along its 19 waypoints.
- `visit` shows the unit in chase view. After `unvisit` the view is black.
  `haunt` alone does nothing, since the person still has this user: call
  `exorcise` first.
- The simulator has one view. The map's picture of the selected unit is that
  view, turned with `visit`; the runner draws it in software while the map is
  open. The chase camera needs some frames to get behind a unit, so the
  mission makes 12 more steps when it stands still.
- **Take command:** `exorcise(person)`, `embark(person, unit)`, `haunt(user,
  person)`. `embark` alone moves the person, but view keys and controls stay
  dead. Tried with flying and parked A-10s, and back again.
- **Two autopilot bits** in the word at `+0x188` of an aircraft: bit 0 is the
  autopilot with the lamp in the cockpit (key A, `0x1005b830`), bit 1 follows
  the path. The stick works when bit 0 is clear. `setTacan` changes both for a
  computer pilot, but only bit 1 for a person with a view. In "Training:
  Takeoff" an A-10 was taken over at 3000 ft and the autopilot switched off:
  the mouse to the right banked it, the mouse back made it climb.
- After `embark` the old aircraft has no pilot. `setTacan(0)`, `setTacan(1)`
  gives it a computer pilot who follows the path; the first call is needed since
  nothing happens if bit 1 is set already.

## Victory tests

Entry 0 in the function table of the scenario object (`0x100be5f8`) decides the
mission. It goes through a list of marked objects: count at `0x100be620`,
6 bytes each at `0x100be624` (`{u32 unit, u16 token}`), symbols of `tok1`, ... from
`0x100be23a`. Bit 16 of `+0xc` marks a destroyed object; `0x10047130` looks for
scenery in a list of what was destroyed. The number is that of the group
(`miss3`), not the place in the mission list.

| Number, mission | Table | Won when | Lost when |
|---|---|---|---|
| 0, Airstrike | `0x1009aa80` | `tok1` (runway) and 3 `tok2` (ammo dumps) destroyed | |
| 1, Blockade | `0x100997c0` | a `tok1` (cargo ship) is at the docks, or 4 `tok2` sunk | 3 `tok1` sunk |
| 2, The Breech | `0x1009cb18` | no `tok1` (tank) has a path any more | one is near the base |
| 3, Bridge Buster | `0x1009c460` | all `tok1` (tanks) destroyed, or `tok2` (bridge) with no tank beyond x = `0x240a07` | a tank beyond it, while the time at its `+0x194` is not over (probably: it shoots) |
| 4, No Brainer | `0x1009b650` | some time after `tok1` is destroyed | a `tok2` (church) destroyed |
| 5, Out'a Business | `0x1009a410` | `tok1` (factory) and 5 `tok2` (oil tanks) destroyed | |
| 6, Drop Zone | `0x1009dd20` | more than half of `tok1` and 3 `tok2` (An-124) destroyed | an An-124 has no troops left |
| 7, The Red Eye | `0x1009c8c8` | `tok1` (727) is at the rendezvous | it is destroyed |
| 8, Smoke 'em | `0x1009bd00` | more than half of `tok1` (trucks) destroyed | |
| 9, Deep Six | `0x1009ac80` | 10 `tok1` and 4 `tok2` sunk | |
| 10, Wreckin' Reactor | `0x10099b90` | `tok1` destroyed | |
| 11, Canyon Run | `0x1009dca8` | `tok1` destroyed | |
| 18, Takeoff | `0x10099758` | `tok1` is above 2000 ft | |
| 19, Landing | `0x1009cab0` | `tok1` stands on the ground without damage | |
| 20, Air-Ground | `0x1009c3a0` | 5 `tok1` destroyed | |
| 21, Air-Air | `0x1009b458` | 2 of `tok1` and `tok2` destroyed | |

The [Mac missions](mac-attack.md) have tests of the same kind. `src/pe32_goals.c`
counts the objects for each report, and `src/mission_goals.c` names the goals.
The map showed them in Cuba's missions, Germany and Red Flag 3. With the four
ships of "Blockade" marked destroyed in the running game, the goal and the
mission's result changed together. No mission has been played through with it.

## Saving a mission

The Mac game cannot do it. The manual describes Save Mission, but
`CA10AttackDoc_DoSave` and `_DoSaveAs` in 1.1 only return "true", the menu
entries are gone, and the simulator has no function for it. Pilots and
preferences are the only things saved.

The port saves [a copy of the whole process](savestates.md). Two other ways were
tried before, both within one process:

- **Game memory:** the data sections of the EXE and the DLL and all Win32
  heaps, about 3 MB, copied between two frames. Loading it 250 ticks later,
  after taking command of another aircraft, brought the player back to the
  first one, and the other aircraft repeated its track to the unit. The palette
  and instrument panel stayed old: DirectDraw surfaces are outside this memory
  and have to be saved or redrawn. For a file that works after a restart, heaps
  must also get the same addresses again, and the runner's own handles
  (sounds, windows, files) must match. Not tried.
- **Mission state:** writing back rotation, position (`+0x10`, 32 bytes) and
  velocity (`+0xb0`, 12 bytes) of an aircraft moved it, and it flew on almost
  as before. A complete save would need every other property as well: damage,
  weapons, fuel, detections, destroyed units, projectiles, and the counters of
  the mission's script.
