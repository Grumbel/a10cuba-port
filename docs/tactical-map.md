# Tactical Map

The Tactical Map edits the flight paths of a mission before you fly it. It opens
from the start screen and from the [menu](menu.md) in flight, in the same window
and in the headset. `a10-mission-planner` is the same map as a separate program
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
not changed. Only list entries 5 to 16 can be planned; the four training
missions use another database.

## Using the map

| Input | Effect |
|---|---|
| Click a chit, `Tab` | select a unit |
| Drag a waypoint | move it |
| `Shift`+click | add a waypoint: on a leg between its ends, elsewhere at the end but before a landing |
| `Delete` | remove the selected waypoint |
| Wheel, `+`, `-` / drag the map / `Home` | zoom / pan / show everything |
| `E` / `G` | all units / grid |
| `Page Up`, `Page Down` | previous or next mission |
| `Ctrl+S` / `F` | save / save and fly |
| `Esc` | leave; asks once if there are unsaved changes |

With a [gamepad](gamepad.md) the left stick moves a pointer.

The panel lists altitude, speed, distance and arrival time for each waypoint,
and sets altitude, speed, target type, terrain following ("Follow"), take-off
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
reproduce are locked: `t_cuba3o43` in the Cuba training missions, and a few
ships and escorts in the Mac theaters.

## Tested

- Every editable path in the Cuba and converted Mac databases survives being
  rewritten and read back (`build/test-mission-plan FILE.db...`).
- In "miss0", an F-15 with an edited path flew the new route in the native
  runner. With a copied but otherwise unchanged path it behaved as before.
- An aircraft whose path had no landing took off at once instead of taxiing.

**Not tested:** flying to the end of an edited mission, new paths for units that
had none (in Cuba every vehicle and aircraft has one), and edited paths in the
Mac theaters in flight.

## Compared with the Mac map

| Mac feature | Here |
|---|---|
| Add, drag and delete waypoints, up to 20 | yes |
| Altitude, speed, target type, terrain following, take-off, landing | yes |
| Assign paths to any friendly aircraft | yes, and to enemies |
| Weapons and fuel for each A-10 | no; only the player's, on the game's own screen |
| Place pilots, choose or switch the A-10 to fly | no |
| Orders during the mission, on a map with live positions | no, only before the start |
| Radar coverage, distance and heading ruler | no |
| Filter chits by country and land, sea or air | no, only friendly or all |
