# Mission database format (`Missions/*.db`)

Reverse-engineered from `A10Sim.dll` (loader `FUN_1001d850`, relocation walk
`FUN_1001e390`/`FUN_1001e640`) and the shipped files. Reader: `tools/a10db.py`
(`python3 -I tools/a10db.py FILE.db --depth 6 --props --paths`). Full text
dump of every structure the reader claims: `tools/a10export.py`
(`python3 -I tools/a10export.py FILE.db -o FILE.a10t`).
Status key: **verified** = matches data, **partial** = understood in outline.

Mission scenarios are not separate files: `CubaModels.db` (campaign),
`CubaNetModels.db` and `CubaTrainingModels.db` each hold a scene graph whose
`scenarios` root contains per-mission subtrees (`miss0`..`miss11`, `qs12`,
`qs13`, `net14`..`net17`). The game picks a mission by its position below
`WORLD`, not by name: list entries 5 to 16 are `miss0`, `1`, `2`, `4`, `6`,
`8`, `3`, `7`, `5`, `9`, `10`, `11`, and the training entries are `miss18`
to `miss21` of the training database. This was checked by finding each
mission's units in the running game. `Cuba*Terrain.db` hold terrain tile leaves.
Game data must not be committed; the parser tests use synthetic data only.

## File layout (little endian, verified)

| Offset | Type | Meaning |
|---|---|---|
| 0 | u32 | magic `0x1a4f92ed` |
| 4 | u32 | data offset (always `0x14`; root node) |
| 8 | u16 | symbol table size |
| 0xa | u32 | symbol table file offset |
| 0xe | u16 | footer entry count |
| 0x10 | u32 | footer offset (colour table; 6-byte records, see below) |

All pointers in the file are absolute file offsets (the loader adds the
mapped base, flag bit 0 of node byte 1 marks "relocated").

**Symbols** are NUL-separated strings; a symbol id is the 16-bit byte offset
of the string in the table (`0` = first string). Unit names, model names,
property keywords, weapon names and place names all share this table.

## Nodes (verified)

Common header, 0x20 bytes: `u8 type` (1 group, 2 leaf), `u8 flags`, `u16 name`
symbol, `u16 count`, `u16 aux`, then six `u32`s at `+8`, `+0xc`, `+0x10`,
`+0x14`, `+0x18` and `+0x1c`. A leaf stores one more word at `+0x20`, the
script-stream pointer, so a leaf record is 0x24 bytes. In the shipped files
every group child array starts at the byte after the 0x20-byte record.

`count` is the child-array length on a group. On a leaf the same field takes
other values (including 0, 1, 96 and 256). The text dump keeps the raw
number. `aux` counts property tokens on a group and script tokens on a
leaf. Group `+0x1c` is a bounding value, often a multiple of the 211200
terrain step. Group `+8` counts all descendants, including intermediate
groups and every occurrence of shared nodes. This matches all 765 groups
across the six databases. `FUN_1001f090` uses that count to advance the
instance number past a subtree. Leaf `+8` remains unknown. Leaf `+0xc` matches the far
distance of the coarsest LOD. Leaf `+0x10` is a bound the loader overwrites
with `1000000000` for `alwaysActive` leaves.

Nodes are shared: one node may be referenced by many parents (e.g. `Ga10g1`),
so treat the tree as a DAG.

Group children are an array of 0x24-byte entries at the group’s `+0xc`.

| Offset | Type | Meaning |
|---|---|---|
| 0 | u16 | Rotation flags, 0 for identity and 7 for rotated placements in the files |
| 2 | i16[3][3] | Local X, Y, Z axes in parent coordinates, signed Q14 |
| 0x14 | i32[3] | Translation in parent coordinates |
| 0x20 | u32 | Child node offset |

For a local point `(x,y,z)`, add `x*X + y*Y + z*Z` to the translation,
dividing the stored axes by 16384. `FUN_10044ce0` takes the X component
from offsets 2, 8 and 14 (decimal). `FUN_1001f090` passes the child
placement and then the parent to `FUN_100446b0`, which multiplies the
matrices in that order and transforms the child's translation through the
parent. Most rotations are yaw only. 85 entries mix Y with X or Z across
the six databases, including tilted lights and training objects.
Terrain tiles are 211200 position units apart. The physical unit still
needs confirmation in-game.

Typical hierarchy: `scenarios → WORLD → missN → cubaN → {cubaNgM groups…}`.
The number in the mission group's name selects its scenario class in
`A10Sim.dll` (time of day, ground colour, weather, victory test).
`cubaN`'s children are the static world (`CUBA`: airports, cities, harbor,
trees…), friendly/enemy force groups, and path leaves `cubaNoM`. A unit
instance is `cubaNgM → model-ref group (Ga10g1) → model leaf (a10)` with the
instance's behaviour in its property block.

## Property blocks (verified for stream grammar)

A token stream of u32 words. Word = `symbol | argcount << 16`; the next
`argcount` words are raw i32 arguments. The group pointer is at `+0x10`.
The u16 at `+6` counts tokens, excluding argument words. This matches
all 2,685 nodes in the six databases. `FUN_1001e640` passes that count
to `FUN_1001d810`, which decrements once per token and skips its arguments.
The reader also bounds the stream at the next known structure.
A token name is a symbol made of letters, digits, `_` and `~`. `{`, `}` and
`|` are tokens as well. Tokens with 0 args are flags or name references
(e.g. `path` followed by the path-leaf symbol `cuba0o57`). In `CEgg` spawn
scripts, `{` ... `}` wraps the things to create and `|` separates alternatives.

Observed tokens (name, args): `pilot` / `chit` (AI brain: `pilot chit a10 a10`
= brain, model), `alwaysActive`, `active`, `discovered`, `detectable`,
`detector`, `radar`, `side(n)`, `token` + `tok1|tok2` + target model name,
`path <leaf>`, `skipTo(wp)` (start at waypoint), `vel0/vel/turnRate(n)`,
`vrandom(n)`, `time(h, m, s)` / `wait(h, m, s)`, `takeOff`, `targets(n)`,
`yaw(min,max)`, `spin(n)`, `directional/nondirectional(...)`, `class(n)`, `armour(hp, type)`,
`debris` plus a prototype name, `blowUp`, `articulate`,
turret/weapon parameters (`rounds`, `burst`, `muzzleVel`, `rate`, `cool`).
**Loadout:** `Weapon(station, count)` (e.g. `AGM65B[3,3]` station 3 ×3;
single-arg form `Mk83[4]` = station 4, count 1; `AIM9L[11,2]`) — same
station concept as the `.lod` files. `AIM9L3/AIM9L4` and `Camera Pth1-3`
appear as zero-arg tokens. Exact semantics of `side`, `targets`, `vrandom`
are partial; compare against missions in-game to confirm.

## Geometry leaves (models, terrain, paths) (verified)

Every type-2 leaf can carry up to three levels of detail. The pointers at
`+0x14`, `+0x18` and `+0x1c` are LOD 0, 1 and 2: nearest and most detailed
first. A zero pointer means that level is absent. `+0x0c` on the leaf matches
the far distance of the coarsest level present (the loader clamps it to
`0x7ffffff`). `+0x20` is a token stream in the same grammar as a property
block. Model leaves store hardpoints, armour and the damage prototype
there; path leaves store the waypoint script. The token count is at `+6` as on
groups. On the A-10, LOD 2 follows the script and precedes LOD 0.

Extractor: `nix run .#a10mesh` (`tools/a10mesh.py`). It writes Wavefront
OBJ/MTL in file position units. `nix run .#a10-model-viewer` reads a `.db`
directly (`FILE.db [NAME]`, left/right to change mesh, up/down to change
LOD, `/` or Tab to find a name). Left and right skip a mesh whose LOD
cannot be read. The viewer still draws an OBJ. Each leaf is shown
in model space with OpenGL ES 2, or OpenGL 3.3 when ES is unavailable.
`--software` selects the CPU rasterizer. Orbit with the left button, wheel
to zoom, `C` toggles back-face culling, `W` toggles wireframe, `R` resets
the camera. The window can be resized. Each face is filled by pairing its
outline edges, so a notch or a girder that runs out and back keeps its
opening. A face with
flag bit 0 stays visible from both sides while culling is on.

### Static scene inspection

The [scene viewer](../README.md#view-a-mission-scene) expands every path
below `--group NAME`. A shared leaf has one mesh and one GPU buffer per
database, with a separate transform for each instance. The viewer composes
placements in floating point and uses a fixed sun direction for the group.
It skips waypoint scripts beginning with a zero-argument `V<number>` or
`v<number>` and leaves without drawable geometry. It also omits a pair of
horizontal quads repeated along the campaign runway. The script on
`rtarg1u` declares a detectable class 9 target with zero hits and debris
`rdam1u`. The adjacent `rundam1uo2` has 50 hits and kills that target.
The viewer interprets these scripts on single flat quads as damage
triggers. Select either leaf directly to inspect its geometry.

`--lod N` requests a fixed level for each leaf. If that level is absent
the group uses its first readable level.

Without terrain the selected group is the origin. With `--terrain FILE.db`
the viewer uses the group's first placement in depth-first order from
the model database root. It draws the entire terrain database in the
same coordinate system and keeps the camera framed on the group. For
example, `HARBOR` has 60 instances of 14 meshes at a group origin of
`(-278663, 409, -1500025)`. The 343 tiles from `CubaTerrain.db` bring the
total to 403 instances. A group can occur at several locations. Select
its parent to see all its placements together.

The runway in `AIR_1` illustrates how layers work. The grass, pavement
and runway surface form a 13-face chain in `cubao8962`. Other leaves
place paint and lights at exactly the same world height. The viewer
draws terrain first, then group instances in traversal order and faces
in file order. OpenGL records depth before painting, with a small
slope-dependent tolerance for coplanar surfaces. The software renderer
keeps the nearest reciprocal depth while painting ties in the same order.
This approximates the original BSP ordering. Intersecting surfaces or
overlapping prototypes can still produce ambiguous results.

Point arrays on horizontal planes in groups use the bottom edge of each
square as the anchor when viewed from above. This keeps the pavement
from hiding lights as they round to pixel centres. Nearer geometry still
occludes the lights.

Use one mission group for a static overview. `WORLD` includes multiple
missions and `ORDNANCE` contains overlapping prototypes. The viewer does
not apply spawn rules, change LOD with distance, or synthesize sky and sea.

### LOD record (0x1c bytes, then payloads)

| Offset | Type | Meaning |
|---|---|---|
| 0 | u8 | observed `3` |
| 1 | u8 | flags; bit 0 is set once the loader has relocated pointers |
| 2 | u16 | unknown; nonzero on shipped meshes |
| 4 | i32 | minimum display distance |
| 8 | i32 | maximum display distance |
| 0xc | i16 | vertex count |
| 0xe | i16 | quantization exponent |
| 0x10 | u32 | vertex payload |
| 0x14 | i16 | number of root face chains |
| 0x16 | i16 | face count |
| 0x18 | u32 | face array |

The vertex payload is `vertex count` signed 16-bit `x, y, z` triples,
followed by `face count` signed 16-bit normals. A stored coordinate converts
to the same units as `sta` arguments and scene-graph positions with
`value * 2^(-exponent)`. A positive exponent means the int16 was shifted left
to fill the 14-bit range (`FUN_1001e9c0`); a negative exponent means it was
shifted right. Normals are Q14: a unit normal has length about 16384.
Weapon-station coordinates on the A-10 sit inside the wing span produced by
this scale. Ten units are about one foot, judging by the altitudes in the
training missions and the speed of an F-15 on a path with a known `vel`.

When the `allLODs` symbol is not selected and LOD 2 exists, `FUN_1001e640`
discards LOD 0 and shifts the other two down. The shipped A-10 (`a10`) is
928/406, 327/150 and 55/25 vertices/faces, switching at 3000 and 15000.

### Face record (0x12 bytes)

| Offset | Type | Meaning |
|---|---|---|
| 0 | u16 | flags |
| 2 | u16 | colour index into the footer |
| 4 | u32 | index list (that many unsigned 16-bit vertex indices) |
| 8 | u16 | index count |
| 0xa | u16 | BSP child, or 0 |
| 0xc | u16 | BSP child, or 0 |
| 0xe | u16 | next face in the chain, or 0 |
| 0x10 | u16 | low byte is a material class |

Ordinary polygons repeat the first index at the end of the list. The draw
walk in `FUN_100345c0` submits every index, so the repeat is a zero-length
closing edge. A few outlines (shadows, some paths) are not closed; path
leaves are often one face whose indices are `0 .. n-1` and whose `y` is 0.
**A flight path runs backwards along its outline:** the simulator (`0x10007ce4`)
takes the index list from the end, so the first waypoint, `V1`, is the last
index. The commands of `V<n>` apply at waypoint n of that order. All 101 paths
seen in 19 missions of the running game were in this order; some are scattered a
little.
`FUN_100212f0` walks the BSP. Bit 0 of the flags draws the back side as well
as the front (the A-10 wing is flagged this way). Bit 2 skips the lighting
in `FUN_10020ec0` (the colour is used as stored). Bit 1 makes that walker
skip emitting the polygon. The model viewer does the same when the LOD also
has a face the game would emit, which is the hidden half of a control
surface. A LOD whose every face has bit 1, such as `cubag578`, is drawn
anyway. Left and right skip a mesh whose selected LOD still cannot be read.

Bits 5 and 6 (`0x60`) are not a polygon. `FUN_10020ce0` stores a back-face
link of `0x7fff` when either bit is set (bit 3 is clear on every shipped
face), and `FUN_100345c0` then calls `FUN_10034260`, which plots one
screen-space point per index. Bit 6 fixes the size at 1 pixel, or 2 when
bit 5 is also set. With bit 5 alone the size is 3 below camera depth 4001,
2 below 9001 and 1 beyond that. The edge pairs in `FUN_1001cfe0` and
`FUN_1001d1e0` use the size for both width and scanline count.

The star fields `STARS00`–`STARS14`, runway and taxi lights, and A-10
navigation lights use these records. Both viewer backends draw unshaded
squares at the stored positions, including in wireframe. The viewer keeps
the palette colours and does not simulate blinking. `a10mesh` exports
Wavefront points. Every face in the six shipped databases has in-range
indices (67,451 faces checked).

`FUN_10020ce0` builds the drawable kept at runtime. Vertex shorts stay in the
mapped file. Each face is copied to a 20-byte record: flags, a back-face
link initialised to `0x7fff` (or `0xffff` when bits `0x68` are clear), the
colour, the index count, the index pointer, the two BSP children, the chain
link, and the class (the low byte of the last disk field). The high nibble
of that class marks a control surface or a light; see below.

## A-10 parts: damage, control surfaces, landing gear (verified)

Mission instances point at `Ga10g1 → a10`, the intact airframe. The moving
parts and the damaged airframes live once, under the `ORDNANCE` prototype
group, and the A-10 flight object (`FUN_10057df0`) attaches them by name.
`FUN_1001ec30` concatenates the model name with a suffix and looks the
symbol up, so the DLL stores `lw~`, `rw~`, `lr~` and `rr~` rather than the
full leaf names.

| Leaf | Class token | Role |
|---|---|---|
| `a10` | `A10` | Intact airframe. `armour(60, 2)`, `gun(10)`, eleven `sta` hardpoints, `debris` / `a10X` |
| `a10lw~`, `a10rw~` | `A10` | Whole airframe with the left or right wing torn down. Same hardpoints |
| `a10lr~`, `a10rr~` | `A10` | Whole airframe with the left or right rudder torn down |
| `a10lwDe`, `a10rwDe`, `a10lrDe`, `a10rrDe` | `CDebris` | The piece that falls off: `inertia(500, 8, 8, 2)`, `spin(7)`, `drag(10)` |
| `a10SH`, `a10SHlw`, `a10SHrw`, `a10SHlr`, `a10SHrr` | `CShadow` | One flat polygon at `y = -21`, the planform of that damage state |
| `a10ng`, `a10lg`, `a10rg` | `CMovingObject` | Nose, left and right gear. `alwaysActive` |
| `a10X` | group | Seven breakup meshes spawned for the destroyed aircraft |
| `a10cpito4`, `a10cpito14` | — | Cockpit shell and a one-triangle marker, parented by `a10cpitg2` |

The gear group `Ga10g10` also holds the shadow group and the damage group.
Its child offsets, composed with the prototype placement of `a10` at
`(0, 80, 0)`, put the nose gear near `(15, -40, 170)` and the main gear
near `(±82, -40, -20)` in airframe units. Each gear mesh is about 18 wide
and hangs to `y = -40` in its own frame (exponent 6). LOD switches are at
2000 and 10000; the far LOD is a single point. The same `ng` / `lg` / `rg`
children exist for `an124`, `B52`, `b727`, `c5b`, `f15`, `f16`, `mig29` and
`su25`. On the MiG-29 the child named `lg` is placed on the positive X
side.

No other aircraft in `CubaModels.db` has a `~` mesh. Destruction of those
types is the shared `armour` / `blowUp` / `debris` path.

### What the flight object does with them

`class(n)` is stored in bits 11..15 of the word at object `+0x88`.
`armour(hp, type)` stores `hp` at `+0x8a` and, when `type < 128`, `type` in
the low 7 bits of that same word (`FUN_10020460`). The A-10 is
class 1 with 60 hit points and armour type 2. `FUN_10060890` subtracts a hit
from `hp + type`. A hit that drives that sum through zero, but not past
-199, sets the hit points to 1 and calls the critical-damage method. One
branch of that roll sets bit 0 on one of the three gear records.

Those records are 70 bytes each (`0x46`), three of them, allocated by
`FUN_10060cb0(3)` and kept at object `+0x2bc`. Bit 0 of the first byte is
the failure flag. The caution display at `FUN_10066ec0` prints `Gear MALF`
when any of the three bytes at `+0`, `+0x46` and `+0x8c` has that bit, and
`Gear Okay` otherwise.

`FUN_10056a60` runs the gear. The extension byte at object `+0x2b6` selects
the pose. Zero despawns the gear mesh (`FUN_10061130`). Any other value
spawns the `CMovingObject` (`FUN_100610a0`) and writes a strut angle at
record `+6`: the nose is biased by `-0xa0`, the mains by `-0x50`, on top of
the fraction of travel still remaining. Retracted gear is absent. There is
no second, retracted mesh.

Wing loss is `FUN_10059080`. Each wing has a channel in the articulate
block at object `+0xee`. When that channel is marked and the sum of its
three deflection samples is below `-0x9f`, the matching swap runs:

- Left wing (`FUN_100591a0`): drawable becomes `a10lw~`, shadow becomes
  `a10SHlw`, `a10lwDe` is spawned, and bit `0x40001` is set at object
  `+0x180`.
- Right wing (`FUN_10059250`): `a10rw~`, `a10SHrw`, `a10rwDe`, bit `0x80002`.

Rudder loss shares one bit, so only one rudder mesh is installed.
`FUN_10059300` selects `a10lr~` / `a10SHlr` / `a10lrDe` and
`FUN_100593d0` selects `a10rr~` / `a10SHrr` / `a10rrDe`, each setting bit
`0x100000` at `+0x180`. `FUN_10059470` is the random structural failure: it
picks a rudder when bit `0x40000` or `0x80000` is already set, otherwise a
wing at random. Each swap replaces the whole drawable. The states do not
stack.

`debris` followed by a prototype name is the breakup. On the intact leaf
that name is `a10X`. `FUN_10020a20` walks the stream at activation and
`FUN_10073760` spawns the named group.

### Control surfaces are vertices

The ailerons, elevators, rudders and speed brakes are faces of the
airframe, tagged by the high nibble of the face class. `FUN_10056070`
collects the vertices of one nibble and snaps each onto the nearest of 14
rest positions compiled into `A10Sim.dll` at `0x100a7e70`. Those positions
are model units; the constructor shifts them by the LOD exponent (5 for
the A-10) so they match the stored int16 vertices. `FUN_10056240` then
moves the snapped vertices every tick, and shows one face of a pair while
hiding the other (flag bit 1) according to the sign of the stick.

| Class nibble | Where the faces sit | Motion |
|---|---|---|
| 11 and 13 | Left wing trailing edge, about `x = -175..-274`, `z ≈ -50` | `Y` from the roll channel. Missing on `a10lw~`, and not animated once that mesh is installed |
| 12 and 14 | Right wing trailing edge, `x ≈ +175..+274` | `Y`, opposite sign. Missing on `a10rw~` |
| 8 | Both horizontal stabilizers, `y = -9`, `z ≈ -233..-256` | `Y` from the pitch channel |
| 9 | Both vertical tails, `x = ±95`, `y` up to 68, `z ≈ -240` | `X` from the yaw channels |
| 10 | Inboard trailing edge, both wings, `x ≈ ±98..±175`, `z ≈ -50` | Four vertices in `Y` from the speed-brake channel |
| 1 | Two centreline faces, `y` from -31 to 22, `z` from 30 to 59 | Toggled by `FUN_10060760` on a 16-tick blink |

The 14 rest positions, in model units, are the wing trail
`(±274, -1, -49)`, `(±175, -11, -54)`, `(±97, -19, -59)`, the tailplane
`(±84, -9, -256)` and `(±10, -9, -256)`, and the vertical tails
`(±95, 68, -241)` and `(±95, -15, -255)`.

Nibble 7 is a 19-face cluster on the nose (`z ≈ 160`, `y ≈ 35`). The
generic spawn and weapon paths can hide class `0x70`; the A-10 constructor
does not. Nibble 5 is a pair of faces at `x ≈ ±49`, `y ≈ 15`, `z = -167`.
Neither nibble is part of the surface animation above.

### Footer colours (verified)

The header's footer is a colour table, one 6-byte record per entry
(`CubaModels.db` has 431). The database object copies the count to `+0x410`
and the address to `+0x414`; `FUN_1007ac60` indexes that table.

| Offset | Type | Meaning |
|---|---|---|
| 0 | u8 | red |
| 1 | u8 | green |
| 2 | u8 | blue |
| 3 | u8 | flag (0, 1 and 3 occur; bit 0 is tested while drawing) |
| 4 | u16 | symbol of the colour group (`mgColor`, `ground1`..`ground4`, `sky1`..`sky3`) |

The A-10's main colour index 189 is `(46, 57, 27)`, an olive green, group
`mgColor`.

## Path leaves (`cubaNoM`, type 2) (partial)

Path leaves use the geometry container above. `+0x20` points at the waypoint script,
the same token stream, keyed by vertex label: `V1 takeOff alt(800) vel(280)
V3 targets(1) V4 targets(11) V6 targets(0) V9 vel(200) V12 land` (taken from
the A-10 wingman path). Labels `V<n>` are 1-based indices into the LOD 0
vertex list. Altitude comes from `alt(n)` tokens, not from the vertex `y`.

## Text export (verified against the shipped databases)

`tools/a10export.py` writes every structure in the database: models,
terrain, ordnance, scenarios, colours and meshes.
`nix run .#a10export -- FILE.db -o FILE.a10t` does the same. On each of the
six shipped `Missions/*.db` files the dump covers every byte: zero `gap`
records, zero undecoded token tails, zero unreadable LODs.

The text is a versioned line format (`a10db-text 1`):

- `symbol OFFSET NAME` and `color INDEX R G B FLAG GROUP`.
- `node OFFSET group|leaf NAME`, then `flags`, `count`, `aux` and `word`
  lines for the other header fields.
- `ptr child` / `ptr prop` or `ptr lod` / `ptr script` give the raw offsets.
- `prop` and `script` list tokens. `{`, `}` and `|` are quoted. Arguments
  stay signed integers. A `raw` line is an undecoded tail.
- `child` / `ref` / `rot` / `pos` / `heading`. `rot` preserves the five
  raw little-endian words packing the flags and nine Q14 components.
  `heading` is the angle in degrees from +X toward +Z of the local X axis.
- `lod` / `v` / `n` / `f` keep the integer mesh: stored int16 vertices and
  normals, then `f FLAGS COLOR CLASS LEFT RIGHT NEXT` and the index list.
  `u16 0x02` is the unknown LOD field.
- `gap OFFSET LENGTH` plus hex bytes, for anything the reader does not claim.

Names outside `[A-Za-z_][A-Za-z0-9_~]*` are quoted. Nodes are listed once,
in file order; a shared model is one `node` and many `ref` lines. A writer
that loads this text back into a `.db` is still to be built.

## Mission editor implications

1. Edit in memory: parse tree → modify transforms / property tokens /
   path vertices → re-serialise with fresh offsets (all pointers are absolute
   file offsets; the symbol table may need new strings appended since ids
   are byte offsets; keep existing ones stable).
2. Safe first edits: unit positions/headings (child-array words), loadouts
   (`Weapon(station,count)` args), `time` and `skipTo` args, `side`. These
   keep sizes unchanged and need no repacking.
3. Adding units needs node duplication + property block growth + repack.

## Open items

- Which missions `qs12` and `qs13` serve. (`net14`..`net17` are the
  [network arenas](arenas.md).)
- Leaf `+8` and `+0x10` (a bound the loader
  overwrites with `1000000000` for `alwaysActive` leaves).
- The live aircraft record beyond the fields named above (`+0x88` class and
  armour, `+0x8a` hit points, `+0x180` damage flags, `+0x2b6` gear
  extension, `+0x2bc` gear records). Position, velocity and which mesh is
  current still need a per-frame map.
- Gear pivot endpoints. The file gives the extended placement; the strut
  angle is computed, and the retracted mesh is not stored.
- What footer colour flag bit 0 changes in the palette, beyond being tested
  at draw time. Face class nibbles 5 and 7 are located but not named.
- Token semantics still unconfirmed in-game: `side`, `targets`, `vrandom`,
  `token`/`tok1`/`tok2`, `discovered`, `skipTo`, `time` vs `wait`.
- Leaf `count` and the LOD `u16` at offset 2 are preserved in the text dump
  and still have no name.
- `.dmo` and `.rec` are input logs, see [recordings.md](recordings.md). `LoadOuts/*.lod`
  is a separate 11-byte weapon header, a fuel dword and an MFC briefing
  string; see [ui-reconstruction.md](ui-reconstruction.md).
- Editor: `a10export.py` writes the text form. No serialiser/repacker exists
  yet; round-trip (parse, write, byte-identical) must be proven before any
  editing.
