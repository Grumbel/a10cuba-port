# Mission database format (`Missions/*.db`)

Reverse-engineered from `A10Sim.dll` (loader `FUN_1001d850`, relocation walk
`FUN_1001e390`/`FUN_1001e640`) and the shipped files. Reader: `tools/a10db.py`
(`python3 -I tools/a10db.py FILE.db --depth 6 --props --paths`).
Status key: **verified** = matches data, **partial** = understood in outline.

Mission scenarios are not separate files: `CubaModels.db` (campaign),
`CubaNetModels.db` and `CubaTrainingModels.db` each hold a scene graph whose
`scenarios` root contains per-mission subtrees (`miss0`..`miss11`, `qs12`,
`qs13`, `net14`..`net17`). `Cuba*Terrain.db` hold terrain tile leaves.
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

Header, 0x20 bytes: `u8 type` (1 group, 2 leaf), `u8 flags`, `u16 name`
symbol, `u16 child count`, `u16 aux` (class symbol for terrain leaves),
`u32 +8` descendant/size count, `u32 +0xc` child-array offset (groups),
`u32 +0x10` **property-block pointer (0 if none)**, `+0x14..+0x1c` extra
words, last word a bounding value. Nodes are shared: one node may be
referenced by many parents (e.g. `Ga10g1`), so treat the tree as a DAG.

Group children: array of 0x24-byte entries
`i32 rot[5]; i32 x, y, z; u32 child_ptr`.
`rot` = Y-axis rotation in 2.30 fixed point: `cos, sin, 1.0, -sin, cos`
(identity = `40000000 0 40000000 0 40000000`). `x,y,z` are signed 32-bit
position units (believed feet: terrain tiles are 211200 apart = 40 miles;
**unit scale still to be confirmed in-game**).

Typical hierarchy: `scenarios → WORLD → missN → cubaN → {cubaNgM groups…}`.
`cubaN`'s children are the static world (`CUBA`: airports, cities, harbor,
trees…), friendly/enemy force groups, and path leaves `cubaNoM`. A unit
instance is `cubaNgM → model-ref group (Ga10g1) → model leaf (a10)` with the
instance's behaviour in its property block.

## Property blocks (verified for stream grammar)

A token stream of u32 words. Word = `symbol | argcount << 16`; the next
`argcount` words are raw i32 arguments. The block has no stored length; it
ends where the next structure in the file begins (the parser derives that).
Tokens with 0 args are flags or name references (e.g. `path` followed by the
path-leaf symbol `cuba0o57`).

Observed tokens (name, args): `pilot` / `chit` (AI brain: `pilot chit a10 a10`
= brain, model), `alwaysActive`, `active`, `discovered`, `detectable`,
`detector`, `radar`, `side(n)`, `token` + `tok1|tok2` + target model name,
`path <leaf>`, `skipTo(wp)` (start at waypoint), `vel0/vel/turnRate(n)`,
`vrandom(n)`, `time(h, m, s)` / `wait(h, m, s)`, `takeOff`, `targets(n)`,
`yaw(min,max)`, `spin(n)`, `directional/nondirectional(...)`, `class(n)`,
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
block: model leaves store hardpoints (`sta(x, y, z)`), `class` and `gun`;
path leaves store the waypoint script. The stream ends at the next structure.

Extractor: `nix run .#a10mesh` (`tools/a10mesh.py`). It writes Wavefront
OBJ/MTL in file position units. `nix run .#a10-model-viewer` draws an OBJ
(orbit with the left button, wheel to zoom, `C` toggles back-face culling,
`R` resets the camera).

### LOD record (0x1c bytes, then payloads)

| Offset | Type | Meaning |
|---|---|---|
| 0 | u8 | observed `3` |
| 1 | u8 | flags; bit 0 is set once the loader has relocated pointers |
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
this scale. Whether those units are feet is still unconfirmed.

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
`FUN_100212f0` walks the BSP. Bit 0 of the flags draws the back side as well
as the front. Bit 2 skips the lighting in `FUN_10020ec0` (the colour is used
as stored). Bit 1 makes that walker skip emitting the polygon. Every face in
the six shipped databases has in-range indices (67,451 faces checked).

`FUN_10020ce0` builds the drawable kept at runtime. Vertex shorts stay in the
mapped file. Each face is copied to a 20-byte record: flags, a back-face
link initialised to `0x7fff` (or `0xffff` when bits `0x68` are clear), the
colour, the index count, the index pointer, the two BSP children, the chain
link, and the class (the low byte of the last disk field).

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

Path leaves use the geometry container above. `+0x20` is the waypoint script,
the same token stream, keyed by vertex label: `V1 takeOff alt(800) vel(280)
V3 targets(1) V4 targets(11) V6 targets(0) V9 vel(200) V12 land` (taken from
the A-10 wingman path). Labels `V<n>` are 1-based indices into the LOD 0
vertex list. Altitude comes from `alt(n)` tokens, not from the vertex `y`.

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

- Unit scale/axes of `x,y,z` (feet assumed) and the mission-to-`missN`
  mapping (`Mission%02d` string 5010, `qs12/qs13`, `net14`..`net17`); which
  terrain DB each mode uses.
- Property-block length is not stored; the parser infers the end from the
  next known structure. The loader's real termination rule is unconfirmed.
- Node `+8` size/descendant count, and leaf `+0x10` (a bound the loader
  overwrites with `1000000000` for `alwaysActive` leaves).
- What footer colour flag bit 0 changes in the palette, beyond being tested
  at draw time.
- Token semantics still unconfirmed in-game: `side`, `targets`, `vrandom`,
  `token`/`tok1`/`tok2`, `discovered`, `skipTo`, `time` vs `wait`.
- Some depth-3 walks of the `WORLD` children (`qs12`, `qs13`, others) hit
  bad pointers in an earlier ad-hoc walker; re-check with `a10db.py`.
- `.dmo` demo and `.rec` recording formats (not analysed).
- Editor: no serialiser/repacker exists yet; round-trip (parse, write,
  byte-identical) must be proven before any editing.
