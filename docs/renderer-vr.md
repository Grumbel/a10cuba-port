# Renderer, resolution, FOV and the road to VR

This document covers what is known about how A-10 Cuba! draws its screen. That
is what decides how far the game can be pushed towards arbitrary resolutions,
an adjustable field of view and, in the end, stereo rendering for VR.

Addresses are virtual addresses in the original `A10Cuba.exe` (image base
`0x400000`) and `A10Sim.dll` (image base `0x10000000`). Function names are
Ghidra's defaults (`FUN_xxxxxxxx`).

## Reproducing the decompilation

`ghidra/DecompileAll.java` writes the decompilation of every function into a
single text file. That makes grepping across the whole binary practical:

```sh
G=$(dirname "$(readlink -f "$(command -v ghidra)")")/../lib/ghidra/support
"$G/analyzeHeadless" data/ghidra-project A10 -import data/disc/A-10Cuba/A10Sim.dll \
    -scriptPath ghidra -postScript DecompileAll.java data/decomp/A10Sim.c
"$G/analyzeHeadless" data/ghidra-project A10 -process A10Cuba.exe -import data/disc/A-10Cuba/A10Cuba.exe \
    -scriptPath ghidra -postScript DecompileAll.java data/decomp/A10Cuba.c
```

Run one instance at a time. The first launch creates `~/.config/ghidra`, and two
concurrent launches race on it. The output is derived from the game, so keep
it under the ignored `data/`. `objdump -d -M intel` covers the few functions
Ghidra misses: 0x408a20 and 0x408bb0 in the EXE. It also mistypes the
thiscall at 0x4043e0.

## The big picture

* Rendering is 8-bit palettized **software** rendering. Almost all of it lives
  in `A10Sim.dll`. The EXE owns DirectDraw: it creates a primary surface and
  one offscreen surface of the mode's size. It hands the offscreen surface to
  the DLL and `BltFast`s it to the primary after each frame.
* The DLL is a port of the Macintosh version. Rects are `{top, left, bottom,
  right}` shorts, and the screen sizes it knows are Mac monitor sizes.
* All 3D geometry (terrain objects, aircraft, the 3D cockpit shell) lives in
  `Missions/*.db` (see [mission-format.md](mission-format.md)). The 2D
  cockpit art lives in `SPDX` resources of the DLL.
* The math is fixed point: matrices are Q14 (`0x4000` = 1.0, see the 3×3
  multiply in `FUN_10044830`), and projection is integer `focal * x / z`.

## Screen modes in the EXE

* The application constructor `FUN_0040d5a0` builds two `CScreenMode` objects:
  640×480×8 and 1024×768×8. The immediates are at `0x40d5e8`/`0x40d5ef` and
  `0x40d60b`/`0x40d612`. Object field `+0x28` points at the active one.
* DirectDraw setup is at `0x408850`: `DDSCL_NORMAL`, then `EnumDisplayModes`
  with the callback `0x408bb0`. The callback marks a mode available only when
  its size matches exactly (`cmp eax,0x280` / `0x1e0` / `0x400` / `0x300` at
  `0x408bd7`..`0x408bf7`). Fullscreen setup at `0x408a20` calls
  `SetCooperativeLevel(0x13)` and `SetDisplayMode` with the selected mode.
* The *Graphics* dialog (dialog 192, DLGINIT 192) has a **Screen Size**
  combo with "640x480" and "1024x768". It is stored as the DWORD
  `HKCU\Software\Parsoft\A-10 Cuba\Preferences\Graphics\Video Mode`. The loader
  is `FUN_004043e0` (settings byte `+9`). **0 = 1024×768, 1 = 640×480**, and 1 is
  the default when the value is missing. This was verified in the native runner.

## Screen sizes in the DLL: four art tiers

The DLL reaches the EXE through the `siminfo` callback table. The DLL's
initializer at `0x100075a0` fills it, and the screen entries are:

| siminfo slot | thunk        | target         | purpose                                  |
|--------------|--------------|----------------|------------------------------------------|
| `+0xf6`      | `0x10007720` | `FUN_1003ccb0` | check a screen rect, return its tier     |
| `+0xfa`      | `0x10007710` | `FUN_1003cdb0` | install the screen descriptors           |
| `+0xfe`      | `0x10007740` | `FUN_1003dcb0` | per-screen operation on `context[idx]`   |

The EXE calls `+0xfe` from `FUN_004183d0` with its descriptor array at
`siminfo_host+0x19e`.

`FUN_1003ccb0(rect, depth)` accepts depth 8 only. It maps the rect size to a
**tier** and clamps the rect to that tier:

| tier | size      | cockpit art (`SPDX` ids) |
|------|-----------|--------------------------|
| 0    | 640×480   | 2xxx                     |
| 1    | 832×624   | 3xxx                     |
| 2    | 1024×768  | 4xxx                     |
| 3    | 1152×870  | 5xxx                     |

Other four-way resource sets, such as `SPDX` 901–904, 911–914 and 921–924,
follow the same tiers. Per-tier layout tables for the cockpit panels and the
view offsets are `0x100a4470`, `0x100a4600` and `0x100a466c` in the DLL data.
They are indexed with `view_mode + tier * 10` or `tier * 0x50`. On top of
that, many HUD and panel coordinates are hardcoded in 640×480 units, for
example `0x1e0 - y` and `(x - 0x140) * 0x7f / 0x140`.

`FUN_1003cb40` allocates five screen contexts (0x68 bytes each, the array at
`DAT_100be6b0`). `FUN_1003cdb0` fills them from host descriptors with a stride
of 0x11c:

* `+8`: surface
* `+0xc`: pitch
* `+0xe`: depth
* `+0x10`: rect
* `+0x1c`: 256-byte table

The context then holds:

* `+0x10`: width
* `+0x12`: height
* `+0x14`: depth
* `+0x18`: tier

**Consequence:** the game supports exactly these four sizes. Anything else is
clamped to the next smaller tier, and the remaining pixels stay unused.
Arbitrary resolutions would need new art (or scaled tier art) and the
hardcoded 640×480 HUD math rewritten. A 3D-only view (no 2D cockpit) needs
much less; see below.

## 3D views, projection and FOV

`FUN_100393e0` sets up the 3D views. It runs after the cockpit view mode
changes, from `FUN_1000e110`:

* There are up to five view windows (`DAT_100b1a4c[i]`, each with a 0x4a-byte
  view record at `this + 6 + i*0x4a`). Each record stores its viewport rect
  relative to the screen centre. The second and later windows are shifted
  sideways by ±0xd8.
* The **focal length** is computed once from the view rect width:

  ```c
  focal = ((rect.right - rect.left) * 0x12d8 >> 12) & ~3;   /* width * 1.178 */
  view.frustum = { focal, -focal, focal, -focal };
  DAT_100b1908 = view[0].focal_x >> 2;      /* x focal used by projection */
  DAT_100b18b0 = view[0].focal_y >> 2;      /* y focal                     */
  ```

  The compiler turned the multiply into a `lea` chain at
  `0x1003952c`..`0x1003954d`, so the constant is not a patchable immediate.
  The same globals are reloaded in `FUN_10039b90`, which handles the
  secondary views. `FUN_10039880` builds an extra view from a rect argument.
* The projection is `x' = DAT_100b1908 * x / z; y' = DAT_100b18b0 * y / z`
  (`FUN_1003e820`). The frustum cull in `FUN_10030f60` and the setup in
  `FUN_1002fb70` use the same globals.

Because the focal length is proportional to the width, the **horizontal FOV is
the same at every resolution**: tan(hfov/2) = 0.5 / 1.178, which gives about
46° if the rect is the full view width (not yet confirmed). The vertical FOV
follows from the same focal and the view height. A higher tier therefore shows
the same picture with more pixels, which matches the screenshots.

**FOV control** therefore means overriding `focal` after `FUN_100393e0`, or
hooking the store at `0x1003954d`. The fixed `>>2` and the 16-bit storage
limit how small the focal (how wide the FOV) can go; VR needs about 90–110°
per eye, so focal ≈ width × 0.4.

## The 3D cockpit

The DLL constructor loads two models: `a10cpito4` (`DAT_100b1200`) and
`a10cpito14` (`DAT_100b1208`). It uses `FUN_1001db40` to look up the name and
`FUN_1001e2d0` to instantiate the model. Both are placed at (0, −0xb0, −0x2a5)
relative to the eye. They are part of group `a10cpitg2` in `CubaModels.db`,
`CubaNetModels.db` and `CubaTrainingModels.db`. In `CubaModels.db` the leaves
are at file offsets 0xbd3e4 and 0xbe668, about 4.7 KB of geometry: a canopy
frame and shell without instruments.

`FUN_1000a390` installs one of them into the renderer
(`renderer+0xb2`, via `FUN_100317b0`). Which one depends on the view mode
(`this+0x190`): mode 2 uses `a10cpito4`, the other modes use `a10cpito14`.
`FUN_10031c70` sets a renderer flag at `+0x1b0`. `FUN_1000a440` copies the
head/view orientation into both models each frame, so the shell moves with
look-around (padlock/snap view). This is the natural starting point for a VR
cockpit: it is already a 3D object rendered by the same pipeline as the
world. The instruments would have to be added as textured quads, using the
2D panel art.

## Status of the port

Implemented in the native runner and the SDL host:

* `a10-pe32-native --screen WxH` accepts any size from 640×480 up to 2040
  wide. For 640×480 it seeds `Video Mode = 1`. Otherwise it patches the
  EXE's second screen mode (`0x40d60e`, `0x40d615`) and its availability check
  (`0x408bea`, `0x408bf9`) to the requested size and seeds `Video Mode = 0`.
  The original bytes are checked first. The software DirectDraw lists the
  four tiers plus the requested size in `EnumDisplayModes`
  (`pe32_ddraw_add_display_mode`). Otherwise the EXE refuses the mode.
* Non-tier sizes work because `FUN_1003cdb0` clamps only a local copy of the
  rect to pick the tier. The screen context keeps the real width and height
  (`+0x10`, `+0x12`), so the 3D view spans the whole screen. The tier's 2D
  cockpit art is drawn at the top left.
* **Hor+ FOV.** The 62 bytes at `0x10039516` in `FUN_100393e0` compute
  `focal = width*0x12d8>>12 & ~3` from the view-manager rect. The runner
  replaces them with a call to `focal_hook` (`install_focal_hook`). It keeps
  the two original stores and checks the bytes first. On screens wider than
  4:3 the hook scales the focal length by `(4/3) / aspect`. The vertical FOV
  then stays that of 4:3, and the extra width shows more of the world. The
  2048-entry span-length jump table at `0x100aaf00` (`FUN_1008d528`) limits
  the width to under 2048.
* `a10-sdl-host --screen WxH|auto` uses `auto` by default. Auto calls
  `a10_screen_for_window` (`src/screen_tiers.h`). A window wider than 4:3 gets
  the tallest tier that fits, widened to the window's aspect (a multiple of 8).
  Any other window gets the largest tier that fits. When the window is
  resized, the host sends input record 8 `{w, h}`, and the runner applies the
  same rule. The game cannot switch modes in flight, so the new size takes
  effect when the runner restarts for the next mission (`restart_mission`).

### Open issues on wide screens

* **The 2D cockpit art is drawn at x = 0, not centred.** The DLL has no
  origin for it: shifting the context rect's left edge does not move it.
  Centring does work by handing `FUN_1003cdb0` (through its thunk at
  `0x10007715`) a descriptor whose base moves `margin` pixels right and
  whose width is the 4:3 one. But then the 3D view is 4:3 as well, i.e.
  pillarboxed. Widening only the 3D view beyond that context crashes.
  * Every context has a dirty-span object (`DAT_100b1a4c[i]`, made by
    `FUN_1001c080`, filled by `FUN_1001c440`). It holds base `+8`/`+0x44`,
    width `+0xc`/`+0x52`, right `+0x50` and pitch `+0x48`.
  * Its span lists are merged each frame by `FUN_1001c510` and
    `FUN_1008d528`, a hand-written span filler. That filler jumps through a
    length table and crashes on reversed spans.
  * Widening the object and rebuilding its lists (`FUN_1001c620`) is not
    enough: something still clips the 3D spans to the 4:3 width. The 3D
    view's window position is computed from context 0 in `FUN_100393e0`
    (`0x10039402`).
* **Instrument sprites show stripes** (G-meter, clock, AoA) on wide screens
  only. They are probably background save/restore buffers that assume the
  tier width as pitch.
* The black canopy frame is the 3D cockpit shell. At 4:3 most of it is hidden
  behind the 2D art; on wide screens it shows to the right of the panel.

## Roadmap to VR

1. **Resolution** (done: any size, with the 2D art of the tier below).
   Centring or scaling the 2D art is still open, see above.
2. **FOV** (done for Hor+ through `focal_hook`). An explicit FOV setting
   would only change the factor in the hook. Wider FOVs still need the
   frustum cull and the 16-bit range limits checked.
3. **Viewport independent of the 2D cockpit**: use the "no cockpit" or
   padlock view modes, where the 3D view covers the whole screen, and render
   into a surface of any size once the clamp is bypassed.
4. **Two passes**: call the DLL's per-frame world draw twice with the eye
   position offset by ±IPD/2 along the view's right vector. The camera matrix
   is the Q14 3×3 plus position handled in `FUN_1000a440`/`FUN_10044830`.
   Each pass targets its own surface (a second screen context). That
   function still has to be isolated from the per-frame simulation update,
   so that the simulation is not stepped twice.
5. **Head tracking**: feed the HMD orientation into the view angles that
   `FUN_1000a440` already uses for look-around (`this+0x198`..`0x19e`).
6. **Cockpit**: render the 3D shell (`a10cpito4`/`14`) in both passes and
   place the 2D instrument art from the `SPDX` tiers on quads inside it.
