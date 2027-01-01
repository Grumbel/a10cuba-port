# Tactical Map

The Tactical Map edits the flight paths of a mission before you fly it, and
[while it runs](#during-a-mission). It opens from the start screen and from the
[menu](menu.md), in the same window and in the headset. `a10-mission-planner` is the same map as a separate program
for any database. It is a native version of the mission planner in the Mac game
[A-10 Attack!](mac-attack.md), which the Windows game does not have.

```sh
nix run .#a10cuba -- --plan               # edit, then press Fly
nix run .#a10cuba -- --plan --mission 7   # start with list entry 7
nix run .#a10cuba -- --plan-new           # discard the plan and start over
nix run .#a10-mission-planner -- FILE.db -o PLAN.db
```

With `--plan`, the plan is kept in `plan.db` in the XDG data directory
`a10cuba-native`. Fly saves it and starts the game from `planned`, a hard-linked
copy of the game directory with its own `CubaModels.db`. The original files are
not changed. The four training missions have their own database
(`CubaTrainingModels.db`), and so their own `plan-training.db` and
`planned-training`. Their entries are positions 19 to 22 in it.

## Using the map

| Input | Effect |
|---|---|
| Click a unit or its path, `Tab` | select a unit |
| Click a waypoint, `Up`, `Down` | select a waypoint |
| Drag a waypoint | move it |
| `Shift`+click | add a waypoint: on a leg between its ends, elsewhere at the end but before a landing |
| `Delete` | remove the selected waypoint |
| Wheel, `+`, `-` / drag the map / `Home` | zoom at the pointer / pan / show everything |
| `E` / `G` | all units / grid |
| `B`, "Briefing" | show or hide the briefing; the wheel or the right stick scrolls a long one |
| `Page Up`, `Page Down` | previous or next mission |
| `Ctrl+S` / `F` | save / save and fly |
| `Esc` | leave; asks once if there are unsaved changes |

What a click would take is outlined in white and described beside the pointer.
With `Shift` held the map shows where the new waypoint goes. `+` and `-` in the
panel repeat while held. With a [gamepad](gamepad.md) the left stick moves a
pointer, which needs less precision than the mouse; the triggers zoom there.

The panel lists altitude, speed, distance and arrival time for each waypoint,
and sets altitude, speed, target type, terrain following ("Low"), take-off
and landing. "as before" means that the previous waypoint's value stays in
force. A path can have 20 waypoints, as on the Mac.

Enemy units are hidden until the mission marks them `discovered`; "All units"
shows them and allows editing their paths. Several aircraft often share a path.
Changing it gives the selected aircraft its own copy, so its wingman keeps the
old route.

Distances assume ten world units per foot, which fits the training
altitudes and roughly the speed of an F-15 following its path. Target names
follow the order of the types in the Mac manual, which `A10Sim.dll` shares. The bright cyan
and yellow areas are flat terrain records drawn in their stored colour.

Around the terrain the map has the colour of the simulator's endless ground: sea
in Cuba, desert in training, which has a single piece of terrain. The scenario
classes in `A10Sim.dll` set it (`plan_ground` in `src/mission_plan.c`).

## During a mission

**Esc** or Alt+T, Back on a gamepad, or "Tactical map" in the menu opens the map
of the running mission. It shows the units your side knows about, where they
are now. The mission stands still at first; `Esc` returns to the flight.

| Input | Effect |
|---|---|
| `Space` / `1` / `3` | pause or go on / normal / triple speed |
| `P`, "Picture" | show or hide the picture of the selected unit |
| `V`, "Look at it", double click on the picture | leave the map and watch the unit from outside |
| `T`, "Take it over" | become the pilot of this friendly A-10; the simulator allows no other type |
| `C`, "Cockpit" | back into your own aircraft, also in the menu |
| `R`, `Q` | restart the mission / end it; both have to be pressed twice |
| `N` | let the aircraft skip to its next waypoint |
| `A` | its autopilot |
| `F` | keep the unit in the centre |
| `B`, "Briefing" | show or hide the briefing |

Above the briefing stand the goals of the mission and how far each one is, for
example "Ammo dumps destroyed 1 of 3". They follow the simulator's own
[victory tests](live-map.md#victory-tests), which can differ from the briefing:
"Blockade" is also won when all four enemy ships are sunk. What loses the
mission is counted below them. Hiding the briefing leaves the goals. Trucks
appear during "Smoke 'em", so the number needed grows there.

The picture in the corner shows the selected unit from outside, your own
aircraft from the cockpit. It moves to the other corner if the unit is under it,
until you drag it to a place of your own.
Once the mission is decided, "Mission won" or "Mission lost" stands at the top.
When you leave the map you are back in the view you came from. Aircraft draw a
trail of where they have been since the map was opened.

Paths of friendly aircraft can be edited as before a flight. The change takes
effect at once and only for that aircraft, and is not saved. The waypoint it is
flying to has a green ring. A waypoint's altitude and speed count from the
moment it is reached. An aircraft that has finished its path gets its autopilot
back with a new waypoint.

Speed returns to normal when the map closes. If the unit you are watching is
destroyed, you are back in the cockpit. A parked unit can be hidden by its
shelter.

After taking over an aircraft in flight its autopilot is still on, as the green
lamp in the cockpit shows. Press `A` to fly it yourself. The aircraft you leave
in the air gets a computer pilot, one on the ground stays there. You can go back
the same way.

The interface behind it is described in [live-map.md](live-map.md).

## What is written

`src/mission_plan.c` only appends to the file and changes the records that must
point to the new data. An unedited plan is identical to its source.

- An edited path gets a new LOD, vertices, face and waypoint script. Its
  placement in `ORDNANCE` moves to the middle of the path, with the largest
  exponent that keeps the vertices within 14 bits.
- A new path adds a leaf called `plan<N>`. The child array of `ORDNANCE` moves
  to the end of the file to make room, and the descendant counts at `+8` of
  `ORDNANCE` and the root grow.
- The unit gets its own property block, since these can be shared too.
- Missing names, such as `V21`, go into a new copy of the symbol table.

Tokens the planner does not know are kept with their waypoint. Paths it cannot
reproduce are locked: a few
ships and escorts in the Mac theaters.

## Tested

- Every editable path in the Cuba and converted Mac databases survives being
  rewritten and read back (`build/test-mission-plan FILE.db...`).
- In "miss0", an F-15 with an edited path flew the new route in the native
  runner. With a copied but otherwise unchanged path it behaved as before.
- An aircraft whose path had no landing took off at once instead of taxiing.

- During "Training: Takeoff", an A-10 in the air got a new waypoint and turned to
  it while its wingman flew on. Watching aircraft and returning to the cockpit
  worked there, also in the simulated headset.

**Not tested:** a real headset and a real gamepad on the live map, the
destruction of a unit that is being watched, flying to the end of an edited mission, new paths for units that
had none (in Cuba every vehicle and aircraft has one), and edited paths in the
Mac theaters in flight.

## Compared with the Mac map

| Mac feature | Here |
|---|---|
| Add, drag and delete waypoints, up to 20 | yes |
| Altitude, speed, target type, terrain following, take-off, landing | yes |
| Assign paths to any friendly aircraft | yes, and to enemies |
| Weapons and fuel for each A-10 | no; only the player's, with "Weapons" on the start screen |
| Place pilots, choose or switch the A-10 to fly | no |
| Orders during the mission, on a map with live positions | yes |
| Watch other units | yes |
| Radar coverage, distance and heading ruler | no |
| Filter chits by country and land, sea or air | no, only friendly or all |
