# Renderer, resolution, FOV and the road to VR

This document covers what is known about how A-10 Cuba! draws its screen. That
is what decides how far the game can be pushed towards arbitrary resolutions,
an adjustable field of view and stereo rendering for VR. See
[OpenXR flight](#openxr-flight) for setup and current limits.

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
* The projection routines divide by `z >> shift`, where `shift` is the
  short at view +0x44 plus four. For example, `FUN_10044ce0` computes
  `x' = DAT_100b1908 * x / (z >> shift)` and likewise for y using the
  negative `DAT_100b18b0`. The near plane is at `1 << shift`. The final
  clipper `FUN_1003f070` subtracts the left and top of the view rect
  to give quarter-pixel coordinates relative to the pixmap.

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
are at file offsets 0xbd3e4 and 0xbe668. The first is a canopy and shell
without instruments. The second contains just one triangle.

`FUN_1000a390` installs one of them into the renderer
(`renderer+0xb2`, via `FUN_100317b0`). Which one depends on the view mode
(`this+0x190`): mode 2 uses `a10cpito4`, the other modes use `a10cpito14`.
`FUN_10031c70` sets a renderer flag at `+0x1b0`. `FUN_1000a440` copies the
head/view orientation into both models each frame, so the shell moves with
look-around (padlock/snap view). The databases of the Mac game have no
`a10cpito14`, so the runner makes one (`forward_shell` in `src/pe32_theater.c`):
without a shell there is no 3D cockpit in the view ahead. The VR path selects the detailed shell and adds a
separate live instrument plane.

## Status of the port

Implemented in the native runner and the SDL host:

* `a10-pe32-native --screen WxH` accepts any size from 640×480 and fits it
  with `a10_screen_for_window` (below), so the game always renders at a
  tier height; the cockpit art would be misplaced at any other height. For 640×480 it seeds `Video Mode = 1`. Otherwise it patches the
  EXE's second screen mode (`0x40d60e`, `0x40d615`) and its availability check
  (`0x408bea`, `0x408bf9`) to the requested size and seeds `Video Mode = 0`.
  The original bytes are checked first. The software DirectDraw lists the
  four tiers plus the requested size in `EnumDisplayModes`
  (`pe32_ddraw_add_display_mode`). Otherwise the EXE refuses the mode.
* Non-tier widths work because `FUN_1003cdb0` clamps only a local copy of
  the rect to pick the tier. The screen context keeps the real width and
  height (`+0x10`, `+0x12`).
* **Hor+ FOV.** The 62 bytes at `0x10039516` in `FUN_100393e0` compute
  `focal = width*0x12d8>>12 & ~3` from the view-manager rect. The runner
  replaces them with a call to `focal_hook` (`install_focal_hook`). It keeps
  the two original stores and checks the bytes first. On wide screens the
  focal length and vertical FOV stay those of the original cockpit tier,
  and the extra width shows more of the world. The 2048-entry
  span-length jump table at `0x100aaf00` (`FUN_1008d528`) limits the width
  to under 2048.
* **Centred 2D cockpit on wide screens.** The DLL lays out its cockpit art
  at the left edge of its screen, so the runner gives it a centred screen
  the size of the art and widens only the 3D view again. The 870-line tier
  is 1152 pixels wide. Calculating its width from 4:3 gives 1160, shifting
  the panel four pixels left and leaving coloured streaks along the HUD
  supports. At 1544×870, `a10_cockpit_margin` gives 196 pixels per side.
  The runner checks the original bytes before patching each of six calls.
  * The call at `0x10007715` to `FUN_1003cdb0` goes to `screens_hook`. It
    copies the five screen descriptors, moves descriptor 0's base
    `margin` pixels right and reduces its width to the tier width. The
    margin is half the extra width, a multiple of 4.
  * `focal_hook` widens window 0 of the view manager back to the whole
    screen. The manager's rect at `+0x10` is the same memory as window 0's
    rect (windows start at `+6`, stride `0x4a`, rect at `+0xa`), so it is
    widened only once. Window 0's pixmap at `+0x18` is a dirty-span object
    (`DAT_100b1a4c[i]`, `FUN_1001c1b0`/`FUN_1001c440`): base `+8`/`+0x44`,
    width `+0xc`/`+0x52`, right `+0x50`, pitch `+0x48`. Its base moves
    `margin` left and its width grows by `2*margin`. Both span lists (`+0x18`
    and `+0x1c`, swapped every frame) are rebuilt with `FUN_1001c620`. The
    hook only widens a window that still has the tier width. Widening the
    rect twice gives reversed spans, which crash the span filler
    `FUN_1008d528`.
  * The cockpit panel is drawn into the 3D pixmap, at `0x1000c477` through
    `FUN_100750e0`. That call goes to `panel_hook`, which adds `margin` to
    the base. Without it the panel sits at x = 0, and the instruments drawn
    into the centred context overlap it with stripes. The semi-transparent
    glass behind the HUD is drawn the same way: `FUN_1000c240` passes its
    rect (context coordinates at `+0x42`..`+0x48`) to `FUN_1000c2d0`, which
    ORs a tint into the target's base. That call at `0x1000c2c0` goes to
    `tint_hook`. Both hooks add `margin` only when the current target
    (`DAT_100b1a5c`) is the widened pixmap.
  * The EXE calls `SIM_ProcessEvent` (`0x100136a0`) every frame with the
    locked surface (`base`, `pitch`). `FUN_10013510` writes that base into
    context 0 (`+2`) and, through `FUN_1001c490`, into the 3D pixmap
    (`+8`). The call at `0x100136b4` goes to `event_hook`, which adds
    `margin` to the base, as `screens_hook` does. Without this, the next
    layout of the instruments uses the unshifted base and draws them
    `margin` pixels left. The layout runs at mission start and whenever the
    cockpit scrolls (Down for the lower panel), through `FUN_100191f0`,
    `FUN_1004e980`, `FUN_10076ad0`, `FUN_10045fd0` and `FUN_10066df0`. The
    call at `0x1001353a` to `FUN_1001c490` goes to `pixmap_base_hook`, which
    keeps the widened pixmap at the surface's left edge. If the pixmap gets
    the shifted base before the frame renders, the canopy struts and
    overlays smear.
  * Cockpit clicks are tested in the same -127..127 space. `FUN_1000ebf0`
    normalizes the rectangles with half of 640×480, which matches the
    mouse while the art fills the window. The EXE's five handlers
    (`0x41fe80`, `0x41ff00`, `0x41ffa0`, `0x420020`, `0x4200a0`) divide X
    by half the full window width. On a wide screen that pulls every
    hotspot toward the centre, so a control on the left answers to the
    left of the button. The runner replaces `idiv edi` at the five sites
    `0x41feb0`, `0x41ff30`, `0x41ffd0`, `0x420050` and `0x4200d0` with
    `cockpit_mouse_div`, which divides by half the art width
    (`width/2 - margin`). Y is left alone: the art already uses the full
    height.
  * Hovering a cockpit control changes the pointer. `A10Sim.dll` loads
    eight monochrome cursors (`RT_GROUP_CURSOR` 2000–2007). The hit test
    only stores the handle; `SetCursor` runs from the flight window's
    `WM_SETCURSOR` (`0x420120`). Windows sends that message on mouse
    input, and a 250 ms timer posts another after a key. The runner
    sends it on mouse input and at the start of each presented frame,
    then forwards `SetCursor` to the host. Holding Ctrl selects the
    cockpit hand; Caps Lock leaves that hand on. `GetKeyState` keeps
    the Caps Lock, Num Lock and Scroll Lock toggles.

### Resizing in flight

`a10-sdl-host --screen WxH` sets the initial window size. The default
`auto` uses `--scale` for a window or the desktop size in fullscreen.
The host sends the drawable size in pixels per eye as input record 8
after a resize and on return from native menus. Both the software
and OpenGL renderers use the same SDL presentation rectangle for flight
and mouse input. OpenXR controls its own eye sizes. While the headset is on
the host reports the window at no less than 1152×870, so that the next
mission gets the largest cockpit art.

* The host always passes `--resizable` to the runner.
  DirectDraw reserves 2040 columns per eye and keeps the cockpit art
  centred on this fixed surface. Its pitch, instrument addresses, art
  height and vertical field of view stay fixed throughout the mission.
  The next mission selects the art tier again using the latest window size.
* At the start of the next primary draw, `resize_view` updates the
  bounds and base of the 3D pixmap and calls `FUN_100297f0` to refresh
  the quarter-pixel clip rectangle. Stereo applies the change once
  before drawing either eye. The host receives only the active columns
  of each eye. The runner adds the omitted left margin to mouse X.
* The previous frame's spans describe the pixels that the software
  filler can reuse. `resize_spans` translates and clips those spans into
  the idle list, clears newly visible strips and records them as zero.
  The panel's layout method (`FUN_1000c090`) clips its mask again.
  This preserves the instruments and the XOR tint on the HUD without
  repeating the two-frame panel setup on every drag event.
* `a10_view_width` rounds the required width up to a multiple of eight
  for aligned margins. SDL crops the extra columns at presentation.
  For example, 1920×1080 uses a 1552×870 game view and OpenGL draws at
  the window's pixel density. The view stays between the cockpit width
  and 2040 columns. SDL adds bars beyond those limits.

### Open issues on wide screens

* The primary cockpit and chase views support live resizing. Auxiliary
  views and the map can retain their original aspect ratios.
* The 3D cockpit shell (canopy frame) shows beside the 2D panel. That is
  the same model as at 4:3, now seen at a wider angle.

## The 3D pipeline

The renderer is a flat-shaded polygon renderer in the Mac style of the time.
The drawing itself is simple. What makes it hard to change is how closely it
is tied to the simulation objects and to the 2D cockpit.

* **Frame draw.** `FUN_10049110` dispatches through renderer vtable slot
  `+8`. This can reach `FUN_10031270` directly or through the wrapper
  calling it at `0x1002d415`. It draws the 3D cockpit shell (`this+0xb2`, through
  `FUN_1001f900`), then the sky and ground, then the object list
  (`FUN_100306e0`, `FUN_100309e0`, `FUN_10030d20`, `FUN_10030f60`). It saves
  and restores the camera globals at `DAT_100b1920`..`DAT_100b193c` around
  the cockpit shell. Field `+0x282` holds a haze level that starts at `0x100`
  and is raised with altitude (`sVar20 >= 0x3f08`).
* **Objects.** `FUN_1001f900` checks an object's depth (`+0x34`) against
  its range (`+0x5a`..`+0x5e`), records it in the list at `DAT_100becdc`, and
  draws it through its own function pointer at `+0x62`. Because each object
  type draws itself, a static call graph covers only part of the renderer.
  From `FUN_10031270` it reaches about 60 functions and 3,200 decompiled
  lines; the per-object draw functions come on top of that.
* **Polygons are 2D by the time they are clipped.** `FUN_1001c8c0(list,
  colour, n, points)` takes screen-space points (shorts), clips them
  against the four view edges (`FUN_1003f1a0`, `FUN_1003f2a0`,
  `FUN_1003f3a0`, `FUN_1003f5a0`, 1200-byte vertex buffers), and
  `FUN_1001c9b0` scan-converts the result into the pixmap's span lists. Each
  polygon takes a 12-byte record from the pixmap (`+0x3c` count, `+0x3e`
  pointer; `FUN_1001c170` allocates more).
* **Fill.** `FUN_1001c510` fills the span lists into the 8-bit surface with
  the hand-written `FUN_1008d528` (and `FUN_1008d774` for a middle band).
  `FUN_1008d528` uses a 2048-entry jump table. The two span lists at `+0x18`
  and `+0x1c` are swapped every frame.
* **No depth buffer.** What is visible depends only on draw order. Haze and
  shading go through palette remap tables (the 256-byte table in each screen
  context).
* **Several targets.** `FUN_1001d640` submits the same polygon to two or
  three pixmaps (`DAT_100b1a38`, `DAT_100b1a60 == 3`). The plumbing for
  several views exists, but every target gets the same projection.
* No textured spans have been seen so far. That has not been confirmed.

## Desktop OpenGL flight

```sh
nix run .#a10cuba -- --mission 1 --screen 1920x1080
```

The [scene renderer](#scene-renderer) builds on this path and is the default
where OpenGL 3.3 is available; `--opengl` selects this path alone. `--original` or the menu
selects the game's own spans. The runner is always started with `--opengl`
and stops capturing polygons when the host sends option 2 (`src/host_input.h`).

This path shares the model viewer's triangulation, mesh upload and
OpenGL backend. The running simulation supplies the polygons, including
the current aircraft pose, damage, LOD, lighting and palette remaps. A
mission needs no separate database selection or reconstruction from
static placements.

* In the i386 runner, `desktop_view` wraps the call at `0x1004a503` and
  selects the main single-window pixmap. `install_render_hooks` verifies every
  relative call before changing the loaded DLL. The files stay untouched.
* The mono face walkers call the software clipper at `0x10033eeb` and
  `0x1003502b`. Their special-colour helpers call it at `0x10033a6e`
  and `0x10034bae`. At these boundaries the i386 hook retains the source
  face through the call. Its count at +6 and index pointer at +8 select
  the original camera-space triples. `FUN_10044ce0` and `FUN_10044ee0`
  write signed shorts at `0x100b1ac0`. `FUN_10045020` writes signed
  32-bit coordinates at `0x100b8248`. Both paths also write the game's
  projected pairs at `0x100b49e8`.
* Calls at `0x1001c7ad` and `0x1001c999` submit clipped faces to
  `FUN_1001c9b0`. Calls at `0x1001ccf0` and
  `0x1001cdba` submit fixed and variable size point squares. All three
  builders accept a zero vertex count. They still update the palette,
  assign a signed priority at +2 and write the mapped colour at +4,
  then return before building edges. The runner uses this path and
  copies camera coordinates while the arrays are current. Point squares
  and faces without a supported source use quarter-pixel pairs.
* At twilight and night, `FUN_100306e0` replaces the daytime sky mesh
  with a solid rectangle. Its single-window call to `FUN_1001c9b0` is
  at `0x100308fd`. The call at `0x1003075e` serves multiple windows.
  Missing the single-window call left the sky competing with the
  software backdrop at priority 1, splitting the sky across the cockpit.
  The `LIVE_SKY` header carries the mapped index and priority. GL draws
  it to the viewport edges without the screen polygon sampling offset.
* `live_fill` wraps the call at `0x1001d468`. The game still submits the
  panel mask at `0x1007cf66` with priority 32000. One rectangle at
  priority 1 underneath it provides a uniform background for the HUD.
  This also lets the span resolver recycle the polygon records in
  chase view, where there may be no panel. The original filler handles
  dirty rows and the HUD band. The completed spans and cockpit pixmap
  distinguish the background, tinted glass, panel and remaining overlays.
  Reading the source of the final DirectDraw copy avoids classifying
  the untouched right and bottom borders as overlays. The runner sends
  the mask, indexed picture, palette and geometry together
  (`src/live_frame.h`).
* On wide screens `resize_view` clears the cached panel height limit at
  panel +0x30. Otherwise `FUN_1007ce20` shortens the viewport on the
  second frame, assuming the opaque panel covers the full width. The
  side margins need live scenery all the way to the bottom.
* A second bounded buffer keeps the clipped pairs, point sizes and
  record pointers locally until fill. If either buffer fills, the
  runner rebuilds the deferred edges at their original priorities and
  finishes that frame in software. Other pixmaps, multiple windows and
  views with an extra clipping region use software from the start.
* `gl_flight_present` triangulates faces in camera space. The vertex
  shader projects with the full depth, keeping the view's focal lengths
  and off-centre origin. For example the 640×480 training cockpit has
  its optical centre at (320,106) and focal length 752 pixels. The
  shader uses clip coordinates `w = z` and `z_clip = z - 2 * near` so
  OpenGL clips triangles crossing the near plane and viewport edges.
  Point squares and other screen-space faces bypass perspective.
* The sun is a single screen-space polygon that visits every third
  vertex of an octagon. All eight corners turn in the same direction,
  even though the edges cross. The triangulator checks for multiple
  ascending chains before using a triangle fan. It splits the outline
  at edge crossings as well as vertex heights so that pairing edges
  from left to right preserves the gaps between the disc and the rays.
* Aerial perspective uses distance from the eye. Camera units vary
  between models, so the runner sends a signed exponent with each
  camera polygon. As in the game's point sizing at `FUN_10033a90`,
  the exponent is the current shift at `0x100b8240` minus the model's
  quantization exponent at +0x20. Multiplying the camera position by
  two to this power restores world units. The fragment shader takes
  the length of the interpolated position so that large terrain faces
  fade smoothly. The first 12,000 units stay clear. Over the next
  190,000 units the blend reaches half its 78% limit. With a sky mesh,
  the scenario light level at +0x35e scales the blue haze. With a flat
  sky, the haze uses its already lit palette entry, including the glass
  bit where the HUD tints the scene. Screen-space polygons lack
  distance information and keep their palette colours.
* The ground backdrop selected by `FUN_10030d20` follows the camera.
  Using its mesh coordinates would leave a clear strip behind distant
  terrain. For these faces the runner supplies the camera altitude
  and world up vector in eye space. The shader estimates distance by
  intersecting each view ray with a flat plane at sea level.
* The fragment shader writes the face priority to the depth buffer
  independently of perspective.
  `FUN_10051dc0` chooses the highest priority among overlapping faces.
  This preserves the game's ordering even when a later submission
  belongs behind an earlier one. The framebuffer holds palette indices,
  coverage and the haze amount. A full-screen pass applies the glass
  bit to the world index, looks up the current palette and blends in
  the haze. VR applies the same blend directly to each eye's colours.
  The panel and overlays stay clear. Areas without geometry show the flat
  background index. `FUN_1001c510` only paints where the spans differ from
  those of the last frame, and the art of the panel lasts because its mask
  always has the same colour. At nightfall the game can run out of its 256
  colours for a frame, though. Then it left out the mask (`0x7cf66`) or gave
  it another index and painted over the instruments. `live_mask` keeps the
  first index and draws the mask in any case. Flight snapshots capture the composited window
  including letterboxing.
* The game still culls geometry and rejects faces before capture. The
  stream only covers the current view and can differ from the original
  along edges because of projection and rasterization precision. OpenXR
  can capture a separate stream per eye. Side-by-side `--stereo` still
  requires the software renderer.

CTest's `flight-gl` checks perspective, near clipping, mixed screen and
camera priorities, haze across model scales and light levels, and overlay
masks using synthetic frames.
With local game files, `python3 -m unittest discover -s tests -v` also
checks the camera stream, background and HUD tint across live resizes
and verifies that terrain fills the lower corners of a widescreen window.
The clock test presses **N** 48 times in training mission 1 to check
the sky and cockpit mask through dusk, night, dawn and daylight.

## Scene renderer

By default (`--new-renderer`, setting `3d-view = 2`) the world no longer
comes from the polygons that the game selects. `src/pe32_scene.c` reads what
the simulation has placed, `src/scene_frame.h` describes the message, and
`src/scene_gl.c` draws it. The runner sends each mesh once; after that a
frame is a list of positions and axes. Only those of billboards depend on
the view.

### What still comes from the game's picture

The game does not paint the world: `live_fill` gives it a flat backdrop instead.
It still walks through all polygons, which takes 0.2 to 0.4 ms of the 50 ms of a
step. That stays, since the callbacks of the objects and the scenery around the
aircraft are part of it. The host needs its picture only for the panel of the 2D
cockpit and for texts over the view. In the cockpit in 3D, in views from outside
without texts, and while the window shows an eye of the headset (`OPTION_HIDDEN`)
the runner sends an `A10_BARE_FRAME` without it (`src/live_frame.h`). At 1920x1080
this takes the runner 1.5 ms instead of 3.6 ms and the host 0.5 ms instead of
0.9 ms.

### What the runner reads

Offsets are relative to the DLL's base. The camera argument of the 3D view
is the scene manager. It has all objects from before culling:

| Where | What |
| --- | --- |
| `+0xd0` u16, `+0xd4` | terrain, buildings, vehicles, trees, effects, shadows |
| `+0xd8` u16, `+0xdc` | flat markings on the ground, in the order to paint them |

| Object | What |
| --- | --- |
| `+0x00` | class: terrain `0x9b290`, shadow `0x99000`, billboards `0x9a510` and `0x9a568` |
| `+0x0c` | flags: `0x10040` not drawn, `0x80` blend the poses at `+0x90` and `+0x10` with `0x45de0`, `0x8000000` turned |
| `+0x10` | pose: flags, local axes X, Y, Z (Q14 shorts), position at `+0x24` |
| `+0x6a` | the meshes of the three detail levels |

- Without the flag `0x8000000` the game ignores the axes in the pose.
- Billboards, such as palms, use the axes at `+0x2ae` of the scenario
  (`0xbe5f8`) instead, which face the camera (`FUN_100232a0`). The sun
  still lights them as if they had not turned.
- Fires (`0x9aae8`) and the classes `0x9a478` and `0x99148` turn to the
  camera in the callback at `+0x18` of their class, which the game calls
  when it draws them (flag `0x4000`). The runner does it for all of them.
  If the callback returns nonzero, the object stays hidden: sparks beyond
  600 points in a frame, which the scene renderer shows anyway, and fire
  trails that are too short.
- Objects whose distance (`+0x34`) exceeds their range (`+0x38`) are left
  out, unless they are part of another (`+0x76`).
- `FUN_1006f910` strews the dots on the water and the bushes around the camera,
  but only makes those that the camera of the game sees. The runner jumps over
  that test at `0x70718` (`keep_scenery`), so they are all round, up to the
  same distance. In mission 1 that is 443 objects instead of 163. Recordings from
  before still match.
- Colour numbers (`FUN_1007ac60`) first count through the database's table
  (object at `0xb1ab8`: count `+0x410`, table `+0x414`), then through
  `0x400` more at `+0x524`, where the colours of the terrain are. Only as
  many as the short at `+0x520` says are in memory. Higher
  ones are lit shades that the game caches. For those the runner looks up
  the original: in the file, or for terrain in the list at `+0x90`.
- A face is lit (`FUN_10020ec0`) if its colour belongs to the main group
  and it lacks the flag 4: `c * (0.5 + 0.5 * max(normal . sun, 0))`.
- Faces that lie on another one, such as windows on a wall, are in a chain
  at `+0x10` of the runtime record. The game draws them after the first one,
  and only if it draws that one, even if they have two sides themselves
  (`FUN_100212f0`, `FUN_100212b0`). From inside a control tower wall and
  windows are gone together. The runner sends them in that order and marks
  them, and the host lets them win against the face below.
- The palette then applies `c * a / 256 + rgb` for the time of day, with
  another pair behind the glass of the HUD. Colours with the flag 1 (lamps,
  fire, some white paint) have their own table, which night does not dim:
  `+0x5c` and `+0x60` of the palette. Then `FUN_004187a0` in the EXE
  adds 25 to every channel.

### What the host draws

1. Sky, stars, sun, hills and ground, see below.
2. The scene, with a logarithmic depth buffer. A first pass writes only
   depth, slightly too far. The second one paints in the order of the lists,
   so that of faces in one plane the last one wins, as in the game.
3. The canopy, with the camera that the game sets for it at `0x10031351`,
   then the instruments from the game's picture and the marks of the
   [HUD](#head-up-display). All 16 missions draw the
   canopy and the sky with `FUN_10031270`; one unused scenario class
   (`0x9af68`) has its own function.

### Shadows

The game has one flat polygon for each aircraft and damage state (`CShadow`), which it lays
on the ground below. The new renderer has shadow volumes instead (setting `shadows`,
`--flat-shadows` for the old ones). The other two renderers still have the flat ones.

- `src/shadow_volume.c` makes them for all solid objects and billboards, once for each
  moment that is shown. The meshes are not closed, so each triangle gets a closed
  prism along the light. Walls between two of them cancel out; about the outline is left.
  Glowing faces and markings throw none. Billboards turn to the sun for it.
- `mark_shade` in `src/scene_gl.c` counts in the stencil the walls behind what is seen
  (depth fail), so the eye may be in a shadow. Then terrain, markings and solid
  objects are drawn once more where the count is not 0.
- A face in the shade has `0.5 - 0.15 * min(3 * n . sun, 1)` of its colour instead of
  `0.5 + 0.5 * n . sun`. Both are the same where the sun only grazes it, so there are no
  stripes. What is not lit gets as much darker as level ground does.
- Where there is no terrain the ground is only a band around the eye. It gets a depth
  only while the volumes are counted. That of markings which go on for miles is
  not exact, and they would vanish in the ground.
- In the cockpit the game hides the own aircraft. The runner sends it with `SCENE_UNSEEN`,
  so that its shadow is there. Its gear and weapons are missing in that one.
- With the sun lower than 3 degrees, as at night, there are none.
- Terrain throws no shadow and does not stop one: that of an aircraft over a ridge can also
  be in the valley behind. Billboards have no shadows on them.

On a Radeon RX 6700 at 1920x1080 they took less than 2 ms for a picture in missions 5, 8 and
12, and 0.3 to 0.6 ms of the processor. The first varies a lot with the clock of the card.

### Specks on the land

Faces of one colour do not show how fast they go by, so terrain, markings and the ground
have small dots, a little darker or brighter than the face. The game's own scenery is only
on level ground.

- `speck` in `src/scene_gl.c` reckons them for each pixel: at most one in a square of
  896 units (27 m), 0.3 to 0.8 m wide, from the place in the world. Nothing is stored, and
  they stay where they are. Cliffs have the squares on their side.
- They fade between 1200 and 3600 feet from the eye. Far away they are larger, about three
  pixels at 1080 lines, since nothing would be left of them otherwise.
- A dot smaller than a pixel gets fainter instead, so it does not flicker.
- Each eye of the headset sees them from its own place, also those on the ground,
  which is otherwise only a band around the eye.
- Water has them too, where it is part of the land. Buildings have none.

### The own aircraft

The game hides the own aircraft in a view from the seat (`FUN_100605c0`), until
something puts it into another place or on something, as at the start of
missions 2 and 9. Then wings and weapons can be seen. The runner marks it with
`SCENE_OWN` if the camera is at the pilot's eye, (0, 44, 169) from `0xa4408`, and
what hangs on it with `SCENE_OWN_LOAD`.

- All places are whole units of 3 cm in the space of the world, so the wing
  jumped by 3 pixels against our cockpit in a roll. But seen from the seat none
  of this moves. The host takes the mean of up to 400 steps in that space
  (`scene_rigid` in `src/scene_motion.h`) and turns the result with the camera:
  0.07 pixels are left. What moves by more than 2 units starts again.
- The pilot's head is above the canopy of this model. A little lower the eyes
  were inside of it, and dark green faces covered the view. The host
  leaves out the upper part of the fuselage from the nose to behind the seat.

### Aircraft from outside

`FUN_1000b0c0` is the camera of the chase view. It adds a rounded way to the rounded
place of the aircraft, and the distance (`+0x1a6`, in 16ths of a unit, 500 to 20000
units) changes in every step while `+0x1aa` is not 0.

- At 500 units the aircraft jumped by up to 2 units in each step against the picture.
  The host follows the place of each object in the eye's space (`scene_track`) and
  moves it by up to one unit, as much as rounding can do.
- Parts have the number of what they hang on, and the mean of their place there, as
  from the seat. Those that move, such as flaps, are blended in that space.
- When a zoom begins or ends, the way of the camera changes by up to 500 units along
  its view in one step. That was taken for another view, which is not blended.
  `scene_jumped` looks at the direction as well.

### Sky and ground

`FUN_10031270` draws them for the scenario (`0xbe5f8`). The message has the
same things in its head and as objects:

- By day the sky has three colours (`+4`, `+6`, `+8`). The game draws them
  as a flat wall 6000 units ahead of the camera and 24000 wide, which shows
  its ends in a headset. We make rings around the camera from the heights of
  its corners. At night (`+0x35c`), twilight (`+0x370`) and in clouds
  (`+0x35a`) it is one colour (`+0x10`, `+4` or `+0xc`).
- The ground is a second wall that turns into a plane, with one to four
  colours (`+0x334`) depending on the height (`+0x33c`). The horizon sinks
  as the camera rises.
- The sun is an eight-pointed star, empty where its rays cross, with 1/32 of
  its distance as the radius. The older paths draw it too large in the
  headset, because the game only sets its size for the desktop.
- Stars (`+0x62`, count `+0x44`) are dots in meshes around the camera.
- Hills (`+0xb6`, count `+0x48`) are flat pictures that keep their distance
  of about 2.37 million units, at random places. The game turns all of them
  like the camera, so they would swing as the head turns. Ours each face the
  camera. They have the haze of the game (`FUN_10031110`, colour `+0x352`).

Our own haze goes over ground and world. It is reckoned for each pixel, from
the way that the light has taken through the air:

- 70% of it lies on the ground and gets thinner by e with each 1.2 km of
  height, so from high up the land below is clearer than that ahead. Within
  about 100 m there is next to none.
- Blue light is scattered more than red. Things in the middle distance turn
  dark blue, and only far away they take the colour of the horizon.
- Around the sun, haze and sky are brighter, orange when it stands low.

The colour of the horizon is the lowest of the game's sky colours, so that the
ground fades into the sky without an edge. The sky goes smoothly from there to
its highest colour instead of in three bands. At twilight and night the game
has one colour, and ours is a little darker above and brighter below it.
Inside a cloud (`SCENE_IN_CLOUDS`) all stays in the colour of the cloud. Hills
keep a fixed haze, as they always are at the same distance and would vanish
otherwise.

The sky is brighter than the screen can show until the glass of the HUD darkens
it, so the picture is kept in floating point. Alpha 0.75 marks colours that
glow, as they have their own table for the glass.

Pictures of missions 1, 2, 3, 5 and 6 agree with the polygon renderer (1, 2
and 5 in chase view too), apart from the hills, which the game places at
random, and the detail of distant objects. `tests/test_scene_gl.py` compares
mission 1. These were also compared by eye:

- gun fire, flares and dusk;
- full night in missions 1, 3, 5 and 9. Lit walls and lamps show from further
  away than in the game, which has them only in its finest meshes. At dusk in
  mission 9 the road is teal for one step of the clock in the game but not
  here, probably because the game rounds to its 256 colours;
- explosions, debris and fires, in a throw-away runner that destroyed
  buildings with their own damage method (`+0x2c` of the class).

All three views keep the simulator's 20 frames per second at 1920x1080,
measured without a window.

### Head-up display

The object at `0xb1974` has a list of parts for the present mode (`+0x8a`,
count at `+0x152`) and eleven places for tapes or numbers (`+0x158`). Each
part draws its marks with XOR `0xc0` into the picture, and again to erase
them (method `+0x10`; `+4` enabled, `+6` shown). The gun cross (class
`0x9a070`) does not set `+6`.

Parts have different sizes and one can be at the end of the game's memory. The
runner keeps a copy of each while it draws, up to the size of the largest, but
only as far as there is memory (`readable`). Without that it crashed in missions
2 and 9 as soon as the HUD was on.

* After the instruments are updated, `src/pe32_hud.c` has all shown parts
  draw twice while its hooks note the lines and glyphs instead. The second
  time is for the scales of the tapes (`0x99d98`, `0x99dc8`), which write
  pixels without a function, so it reads those from the part. Then it restores
  the parts, and the game does not notice.
* Pixels of the original marks are what the glass has, XOR `0xc0`. The mask
  calls them glass, so the host never shows them.
* `src/hud_gl.c` draws the marks with smooth edges at the size of the window.
  The pitch ladder comes in 16ths of a pixel.
  The places of its numbers, which the game rounds to pixels, do here, too.
* Nothing of this turns with the camera between two steps: the pitch ladder
  (`FUN_10016460`) follows pitch and roll but not the heading, and has a scale
  of its own (`0xa50c8`). The runner sends these, and the host blends them.
  Flight path, bomb sight, waypoint and target boxes go straight from where
  they were a step before. With the turn of the camera instead, all lines shook
  20 times a second in every curve. All else is up to a step ahead.
* In the headset the marks are far away, as before, and only seen through the
  glass. The older path also shows a faint copy on the glass itself.

## Side-by-side prototype

Run `nix run .#a10cuba -- --mission 1 --stereo` for parallel viewing.
Use `--eye-offset -16` for cross-eye viewing or `--eye-offset 0` to
compare two passes from the same position. The sign selects the display
order. The renderer always draws the left eye first. The default magnitude
of 16 camera units exaggerates depth so the shift of the hangar is visible.
The camera's physical scale still needs calibration.

The SDL host fits a game screen into half the window width and the full
height. For example, `--screen 3840x1080` gives two 1552×870 images.
Mouse coordinates in either half map to the same cockpit. The runner's
own `--screen` argument is the size of one eye. Its frame pipe and PPM
dump contain the combined image. Native SDL menus stay monoscopic.

### One simulation update, two world views

The runner checks the instruction bytes before patching the loaded DLL.
The files on disk stay unchanged.

* In `FUN_10013510`, the call to `FUN_100329d0` at `0x10013546` advances
  the simulation. The virtual call at `0x10013558` reaches
  `FUN_1004a4c0` via `0x10032ce0`. The latter loops over active cameras,
  then calls `FUN_1001d430` once for palette handling and span filling.
  The runner intercepts the call to `FUN_10039b90` at `0x1004a503`
  inside that loop. Only single-window views on the first pixmap qualify.
  During panel setup and full redraws the host receives a duplicated view.
* `FUN_1004b630` caches a 32-byte transform at camera `+0x52`. The hook
  at `0x10039d54` runs after any look-around rotation. As seen in
  `FUN_100453c0`, the first Q14 matrix row at `0x100b1922` gives the
  right vector. Translate the position at `0x100b1934` and the cached
  position at camera `+0x66` together before `FUN_10031e70` derives a
  second transform at renderer `+0x2ac`. Restore the centre between
  draws and rebuild the derived transform at the end.
* `FUN_1006f910` adds scenery during rendering. Invoking it on both
  passes produced extra triangles near the horizon in the second eye
  even at zero offset. The hook at `0x1004913e` runs it once from the
  centre. The instrument callback at `0x1007cecc` also runs once, so
  moving gauge needles match. Each pass still submits the panel mask.
* In chase view the call at `0x100607e0` to `FUN_10060db0` applies
  suspension compression to each wheel's world Y at `+0x28`. Repeating
  it raises the landing gear between eyes even at zero separation.
  The runner tracks which aircraft have received this update across
  the stereo passes and the extra VR desktop pass. An aircraft first
  visible to the second eye still receives its update.
* The first pass calls `FUN_1001c510` and saves the offscreen pixels.
  The second uses the same working surface so the prior span list
  describes the pixels present. The original final fill writes the
  right eye. DirectDraw applies the same `BltFast` rectangle to the
  saved eye, preserving the untouched bottom and right borders, and
  packs both halves with a shared palette. The width limit of 2040
  applies independently to each eye.

### Checks and remaining work

With local game files, the built runner and SDL host, and `qemu-i386`,
`python3 -m unittest discover -s tests -p test_stereo.py -v` checks
a zero-offset frame and the direction of the hangar edge displacement
in both viewing orders. A longer comparison of the indexed frame pipe
matched every pixel at zero offset across 250, 300 and 150 frames in
missions 1, 2 and 5 at 640×480 per eye and 100 frames in mission 2 at
1544×870 per eye.

The 2D cockpit and HUD remain flat. The 3D shell also has zero disparity
because `FUN_10031270` temporarily clears the camera position. Other view
modes, effects and prolonged gameplay need more testing. The desktop
experiment keeps parallel axes and a shared symmetric projection.

## OpenXR flight

The x86-64 Linux flake builds the SDL host with the OpenXR loader,
OpenGL, GLX and EGL. The game files stay local. Start an OpenXR runtime
with a headset connected. The standard loader uses the active runtime
manifest. Set `XR_RUNTIME_JSON` to an absolute manifest path to select a
different runtime for one launch.

```sh
nix run .#a10cuba -- --vr --mission 1
```

Or switch it on in the [menu](menu.md). Under Wayland the runtime needs
`XR_MNDX_egl_enable`, under X11 GLX is used. Both paths require
`XR_KHR_opengl_enable` and a desktop OpenGL compatibility context. The
OpenGL driver and the runtime must be able to share GPU images. The flake
puts libuuid, GLVND and the Vulkan loader on the library search path so
SteamVR can load them by name. The host preloads these libraries when it
starts OpenXR. CMake detects the dependencies outside Nix and supports
`-DA10_OPENXR=OFF` for a desktop-only build.

The world and canopy are drawn with the flight shaders, or from the game's
software spans with `--original`. The headset needs an OpenGL 3.3
compatibility context in both cases.

### Switching while the game runs

* `vr_open` and `vr_close` create and release everything, any number of
  times. The host shares one GL context between the flight and the headset
  and creates it at the start, whether or not a headset is used.
* The runner always has the shared mailbox. It draws the two eyes only when
  the host has posted a request, and an ordinary desktop frame otherwise. The
  eyes and the desktop therefore share one process and one mission.
* The cockpit art of a mission stays as it was chosen at its start. The
  mailbox carries its size. After switching on in flight with a small window
  the instruments are coarser until the next mission.
* The vertical sync of the window is off while a session exists, because
  `xrWaitFrame` sets the pace.
* When the runtime ends or loses the session, the menu opens with the reason
  and the game goes on in the window.

**auto** keeps the session and submits frames without layers while nobody
wears the headset. Sources, best first: SteamVR's proximity sensor, the
`XR_EXT_user_presence` extension, and whether the session is visible. A second
SteamVR client in the same process would end the OpenXR session, so
`src/vr_wear.c` starts the host again as a side process
(`--openvr-wear`) that reports the sensor through a pipe. A sensor that has
never been covered is not trusted.

The cockpit uses the OpenXR LOCAL origin and heading. The game leaves
the seat offset unchanged when a session starts or resumes and when
the runtime changes its reference space. Only **Ctrl+R**, a click of the right
stick or the menu sets the
seat origin to the midpoint of the eyes and resets heading while keeping
pitch and roll relative to gravity. The start screen, lists and maps
appear on a plane 2 m in front of the seat, with a mouse pointer. The menu
is nearer than the instruments. Use the existing keyboard, mouse
or gamepad controls. There are no XR controller bindings.

### Desktop mirror

Select the initial desktop view with `--vr-mirror 2d|left|right|both`.
**Ctrl+M** or the menu cycles through these modes. The default for
`--vr` is the regular cockpit. Use this view to operate cockpit
controls with the mouse. The default for `--vr-sim` is both eyes side
by side. Menus always use their original 640×480 layout on the desktop.

The host copies each selected eye directly from its OpenGL framebuffer
before releasing the swapchain image. It fits the images to the window
at equal height with their original aspect ratios. Resizing the window
and toggling fullscreen affect only the desktop. The game still draws
the 2D cockpit to update the instruments. VR snapshots always contain
the full stereo pair regardless of the mirror setting.

### Headset resolution

Use the per-application resolution setting in SteamVR. The host prints
`OpenXR eye targets` with the recommended size of each eye on startup
and after a change. It listens for the
[OpenXR view configuration event](https://registry.khronos.org/OpenXR/specs/1.1/man/html/XrEventDataViewConfigurationViewsChangedEXT.html)
when the runtime offers `XR_EXT_view_configuration_views_change`.
Otherwise it checks for new recommendations every two seconds. If the
runtime keeps the same recommendation throughout a session, relaunch
the game to pick up the setting.

The host replaces both swapchains between frames. If either allocation
fails it keeps the old pair. Each game frame carries its own projection
so the previous frame stays usable while the first new pair renders.
The `VR eye` lines show the internal world and output sizes. The world
includes a 5% border on each side for late rotation. Its dimensions are
limited to 4096 pixels per axis. Beyond that limit the host scales the
image to the requested output while preserving the field of view.

### Rendering

* `src/vr.c` locates two views in OpenXR LOCAL space for the predicted
  display time. `src/vr_math.h` converts each quaternion from OpenXR's
  negative Z forward to the game's positive Z forward and expresses it in
  the seat basis, including any manual offset. We estimate ten camera units
  per foot from training mission altitudes. Translation travels in Q8 until
  the runner rotates it into world space and rounds to whole camera units.
* A Linux memfd shared through descriptor 6 holds a single request and
  response (`src/vr_protocol.h`). The host can replace an unclaimed pose.
  Once the runner claims it, the two eye transforms, pictures and palette
  stay together until the host uploads them. The host polls the desktop
  pipe between headset frames so tracking continues during slower draws.
* The host asks for no pictures of the eyes (`want_scene`) while it draws the
  [scene](#scene-renderer) by itself. The runner then only makes the ordinary
  desktop pass, which has the instruments, adds the scenery and tells the
  scene of the detailed shell `a10cpito4`. That took away 3 to 5 ms of about 7
  in each step under `qemu-i386`, at 2016x2240 for each eye. Without a scene,
  such as after a switch in the menu, the host asks for pictures again.
* `vr_eyes` in `src/pe32_native.c` makes two passes with a private
  pixmap and a copy of the single-window view. It temporarily registers
  this pixmap in slot zero so `FUN_1001d490` can refresh palette pointers
  if scenery reallocates the colour tables. Each eye uses its own
  off-centre view rectangle. The larger of the two pixel densities in
  tangent space determines the focal length, rounded up to a multiple of
  four. The rectangle is rounded out to multiples of eight pixels.
  The hook at `0x10039d54` composes the Q14 eye rotation with the game
  camera and applies the eye translation. The hook at `0x10031351` repeats
  this in the shell's local coordinate system and selects `a10cpito4`.
* The private pixmap allocates edge lists for the maximum height once.
  The right-edge sentinel at `0x100a7d58` normally expires on row 1024.
  In VR we extend its lifetime at `+0x16` to 4096. Setting pixmap `+0xae`
  lets `FUN_1001c510` stop after `FUN_10051dc0` writes the visible spans
  to the mailbox. OpenGL fills these spans in the world texture, bypassing
  the x86 filler's 2048-pixel limit. A row contains a count followed by
  packed exclusive right edges and palette colours.
* With the OpenGL view, `stereo_view` owns the draw call at `0x1004a503`.
  Each eye captures its own projection and polygons. The DLL resolves
  a flat backdrop to recycle the polygon records. A successful capture
  replaces the eye's spans in the mailbox with the polygon stream.
  If a capture buffer fills, that eye keeps its software spans.
  The host draws the polygons directly into the eye texture with
  the current palette and a depth buffer for layer priorities. Both
  paths use the same texture orientation and late projection.
* The desktop draw runs last and updates instruments once. With
  the OpenGL view, the 2D mirror uses its own desktop polygon stream.
  `capture_mask` reads the completed spans at pixmap `+0x1c`. The
  remapped mask colour from `0x100c3778` identifies panel artwork, and
  the tint bit at `+0x92` identifies the HUD glass. The host draws the
  live panel 75 cm ahead, approximates the tint and projects additional
  markings over the forward view at optical infinity.
* With the [scene renderer](#scene-renderer) the polygon streams of the eyes
  are not used. The host draws the world and the cockpit's shell straight into the swapchain image for the pose of that
  headset frame (`gl_flight_scene_eye`), without rounding, so the canopy moves
  with the panel. In the older paths each eye moves in steps of a camera unit
  (30 mm) and only with the game's 20 frames per second; that was the wobble
  of the cockpit.
* The simulator takes a step every 50 ms (`+0x44` of the object at `0xb11cc`
  is 20). It can blend poses itself between two steps (`+0x48` of 256), but
  never does here (`+0x198` is 0), and would have to draw everything again
  each time. Instead the host keeps the last two steps of the scene and shows
  a time between them (`src/scene_motion.h`), so the world moves in every
  picture of the headset or window. It is up to a step behind the instruments
  for that. With `--script` or `--max-frames` the window has exact steps.
  Objects carry their address as an identity. Another view, very fast things
  and large turns are not blended. In mission 2 the way between two pictures
  11 ms apart differs by 1.3% (rms) from an even speed, and by 0.8% on the
  desktop.
* The shell `a10cpito4` spans 2293 units, the A-10 seen from outside 574,
  which is 17.5 m and right. So the game's cockpit is four times too large,
  which only two eyes can see. At a quarter of its size the dashboard would
  be 57 cm ahead and the panel, at 75 cm, seem to lie behind it. The host
  draws the shell at a third: dashboard 76 cm, arch about 47 cm ahead.
* For every valid headset frame the host projects the latest eye images
  into the runtime's asymmetric frusta at the recommended swapchain sizes.
  Rotation since the game draw is applied before submission. The
  panel and dialogs use the latest eye positions as well.

### The whole instrument panel

The panel is one picture, `SPDX` 901–904 (1152×1206 in the largest size). The
game shows 870 rows of it: view 1 from the top, view 2 from row 336 (rectangles
at `0xa47f8`, top, left, bottom, right, two for each size). For each view it
makes a new object of class `0x99990` (constructor `0xbd50`, update `0xc540`).
Each instrument is enabled if it is within the rectangle (`FUN_1004b820`), and
the update also asks these flags:

| offset | meaning |
| --- | --- |
| `+0x08`, `+0x28`, `+0x2c` | outline, screen, cockpit |
| `+0x32` | art |
| `+0x4c`, `+0x4e`, `+0x50` | instruments at the HUD, the HUD, lower instruments |
| `+0x52` | first update: draw all |

`src/pe32_panel.c` makes one more such object for the headset, with a rectangle
of the whole art, no HUD, and memory of ours as its screen. Instruments draw at
`0xbf03c` (first pixel) with the pitch at `0xbeec0`, which are ours during its
update. The simulator must not notice:

* The update clears the flags of what has changed (`+0x184` of the aircraft),
  so ours get those from before the game's own update.
* It sees copies of the cockpit, the aircraft and the weapon stations. These
  have no radar warnings, no test of them and no TV, because the list and the time
  of the test belong to the game's panel, and we draw the TV by ourselves. Both of its views show
  those two instruments.
* The random numbers and the globals are put back.

Rows that the game shows come from its picture, the others from ours. Windows
and edges are where the art has them, not where the game's polygon is. The
panel stays at its place when the game changes between the views; its lower
view (key 2) only turns the HUD off. In the largest size the art moves by 336
rows but the middle of the view (`0xa4470`) by 335, so the latter counts.

### The small screen

Byte +0x4ca of the aircraft has its page: 0 off, 1 TV, 2 damage, 3 test. The TV
shows a picture only with a Maverick: switch the master arm on (M) and select its
station (F3 in mission 2). `src/tv_gl.c` draws it into a texture, which goes on
the cockpit in 3D, over the game's panel in the window, and over the flat panel of
the headset.

* In the game the TV (+0x17e of the view, made by `FUN_10039880`) is no camera
  but a second window to what the view's camera sees, around the point straight
  ahead. +0x3e of it is the zoom (byte +0x4cb of the aircraft, Shift + Up and
  Down), a shift of the projected points. +0xa to +0x10 are its edges: top, left,
  bottom, right in pixels. The arrow keys move them by +0x4ce and +0x4d0 of the
  aircraft, from -0x800 to 0x800.
* The four corners in the middle have a fifth of the size of the screen, twice
  that for each step of the zoom. The marks at the edges are the way of the keys.
* The runner takes the TV out of the view while the game draws (`take_tv`),
  since the polygons for two windows come from other routines. Before that a
  Maverick brought back the game's own renderer and the flat cockpit.
* The panel has to see the TV, though (`panel_view`): `FUN_1000c540`, which opens
  and closes it, runs while the view is drawn, from `FUN_1007ce20`. As long as it
  was hidden there, each new selection of a Maverick made another one. Then
  closing the TV crashed the game at `0x1008d817`: `FUN_1001c2a0`, which takes a
  pixmap off the list, only works for the last one, so the freed one was painted.
* An infrared Maverick (AGM-65D) sets short +0x374 of the scenario. Then all that
  is seen on the TV and through the glass of the HUD gets other colours
  (`FUN_10031cb0`): a part becomes c = grey * (1, 0.41, 0.17), a quarter of it by
  day and nearly all at night, always half for lamps. After that comes the tint of
  table 1 of the palette, as for the glass (`scene_gl_glass`). In the cockpit in 3D the
  shader does this inside of six planes from the eye through the edges of the
  glass (`cockpit_gl_glass`). The flat panel of the headset has the same planes.
* The list of damages has the conditions of `FUN_10066ec0`. The test counts its
  steps at 0xc1b88: marks of three sizes up to 30, then a line of text every ten,
  until 120. Our lines show our own letters.

### The cockpit in 3D

With the new renderer `src/cockpit_gl.c` draws a cockpit of our own in place of
the game's shell, unless the headset page of the menu says otherwise
(`vr-cockpit`). It is made from code, in metres from the pilot's eye, and has
the look of the game: brown frames, grey panels, white knobs.

* The panel is at the same place in the view as the game's, 75 cm ahead. From
  row 868 (of 1206) it leans 24° to the pilot. Dials are sunk by 4 to 14 mm,
  handles, knobs, buttons and lamps stand out by 3 to 16 mm. The tables have
  their places in the largest art. The glare shield goes on along the line of
  sight.
* It needs no pixels of the game's panel, only the size of the art and whether that
  has the glass of the HUD. For the headset the runner leaves them out
  (`panel_left_out` in `src/vr_protocol.h`) unless the game has drawn over the
  view. That took the host 3.7 ms for each step of the simulator, now 0.02 ms. After a change to the flat panel under the menu, which stops the game, the
  host asks for one more frame (`vr_has_scene`).
* Nothing in it is the game's picture. The [small screen](#the-small-screen)
  has one of our own (`add_screen`): `OUTLINE` is the upper edge, `DIALS` the faces, `PUSHES` the
  red buttons, `WHEELS` the ribbed wheels, `add_striped_plate` and `add_beam`
  what is below the glare shield. The right half of these two is a mirror image
  of the left around column 582.3.
* Our colours (vertex colours from 2 on, `by_day`) follow the game's palette:
  25 + (v - 25) * gain, where white tells the gain. At night 66 becomes 39, not
  24. Lamps that are lit stay as bright as by day (`lens`).
* The panel is made once in a flight, and again when its size or its place in the
  view changes. This takes about 0.1 s. It has 71,000 triangles.
* A stall or the gun shakes the view by up to 3 pixels in each step (the end of
  `FUN_1000e8c0`; the view has the present offset at `+0x1d8`, x and y). The
  runner takes that out of the panel's place, for the headset at once and for
  the window with `PANEL_SHAKE`: the panel stays, the world moves. Before, the
  panel was made anew in each step of a stall, so the cockpit flickered.
* The frames, walls and controls around the panel have the light of the sun and
  the colours of the time of day.
* The needles are ours. The runner takes the angle that the game has for each
  (`src/pe32_panel.c`: methods 0x4cbc0, 0x4d080, 0x4d2f0 and 0x4ce30, and
  0x4ccd0 for the altimeter), which is more exact than the pixels of its line
  (0x6eb00), and leaves that line out of the picture. The mailbox has the list.
  The host turns them on between two steps of the game.
* Scales, numbers and labels are ours (`src/cockpit_ink.c`). They are in a
  texture of 4608x4824 with only the ink, four times as fine as the largest art,
  with mipmaps so that thin lines do not flicker. It is drawn once, in 40 ms.
  Lines were measured in the art; they are regular to 0.4°. The names of the
  buttons are not in there.
* Plates, housings and screws are ours, too (`PLATES`, `HOUSINGS`, `SCREWS`,
  `add_housing`). Housings stand out by 2 mm, with round edges. They have the
  greys of the art.
* The frame of the HUD is ours down to row 377 (`add_hud_frame`), nothing of the
  picture is left there. `HOLDERS` are slabs with a round edge for the left, the
  right is their mirror image. Behind the glass they end after 6 mm: the leftmost
  letter of the HUD is right at the edge. The compass (`add_compass`) is a drum
  with 27 pixels for 30 degrees in the middle. The game writes 0 for north, and
  its numbers go down to the right. The heading is the fourth of
  `vr_mailbox.horizon`, from the function at 0x45c40, and turns between two steps.
* The game has art of 640, 832, 1024 and 1152 columns. In the smaller ones
  everything is 4 rows lower or 8 higher (`cockpit_art_shift`), and a few knobs
  and labels of the lower panel are some pixels elsewhere, which we do not
  follow. The headset and windows from 1152x870 on have the largest.
* Levers and knobs are ours, too. The runner takes the position of the master
  arm, gun rate, fuel door, HUD mode and release mode from the panel object
  (pictures of class 0x9b7b8 at +0x6b2, +0x67a, +0x65e, +0x5b6 and +0x5ee, with
  the position at +8). The host moves its own (`CONTROLS`) in 0.1 s. PUSH TO JET
  turns with the release knob. The fire extinguisher and both fuzing knobs never
  move in the game.
* The horizon is a ball (`add_horizon`). The runner reads pitch and roll of the
  last picture from the object at +0x13aa of the panel (+0x2a, +0x2c; 65536 for
  360°). As in the game (0x77940, 0x78b40) 45° of pitch are the radius of the
  ball, there is a mark every 10°, and the ring around it only rolls. Sky and
  ground are the colours 0xe0 and 0xe4. The airplane stands before it.
* The ball below the horizon shows slip. The game draws it with the object at
  +0x950 of the panel (0x4c4d0), and ours is at the same place: pixels from the
  left end at +0x1c, of the number at +0x1e. 0x1000a9a0 adds gravity to what the
  last step gave to the speed of the aircraft (+0x142) and turns that into its
  axes (+0x1ce of the cockpit). The ball goes to -3000 * right / up, 256 for an
  end of the tube (about 5°), on average over 16 steps (0xdf00) and by one pixel
  in a step.
* The counters are drums with digits of our own (`WINDOWS`, `DIGITS`). They
  roll between two steps of the game, each while the one to its right goes from
  9 to 0. The values are from the aircraft: height at +0x28 in tenths, rounds
  +0x226, chaff +0x22e, flares +0x230, ripple +0x21a and +0x21c, release +0x232.
  The total of the fuel, in tenths, is the third argument of the call at
  0xd698.
* The messages over the flight come from the aircraft, too
  (`src/pe32_status.c`). Trim is a signed byte from -32 to 32 at +0x243 (pitch,
  nose up) and +0x244 (rudder, left). Flags at +0x188: 1 autopilot, 2 TACAN, 8
  master arm, 0x10 high gun rate; at +0x189: 1 ECM, 2 SAS. Release mode +0x215
  (jettison, single, pairs, ripple single, ripple pairs), flaps +0x246 (0, 42,
  85, 127), gear +0x2b6 (positive while it goes down or is down), HUD mode
  +0x4c4 (off, NAV, CCIP, PAVE), +0x4c5 bit 4 for the barometric altimeter, MFD
  +0x4ca. The person of the player (0x74cd0 with the number at 0xc32a8) has the
  aircraft at +6.
* Lamps, the 15 lit buttons and the labels of the weapon stations are ours
  (`add_lamps`), with letters made of strokes (`LETTERS`). `struct vr_lamps` has
  a bit for each and a number for each label. The runner reads them from the
  panel object: lamps are of class 0x9b7b8, too, with the state at +8
  (`LAMPS`, `RWR_ROW`, `HUD_ROW`, `STATION_LAMPS` in `src/pe32_panel.c`), and
  the 11 labels begin at +0x12b8, 0x16 bytes each. The buttons of the MFD follow
  byte +0x4ca of the aircraft: 0 off, 1 TV, 2 damage, 3 test. The mesh is made
  again only when one of them changes.
* The lights of the gear (+0x88e) and of the angle of attack (+0x8c2) do not
  keep their state. The runner takes it from the calls at 0xd519 (to 0x4bb30:
  three bits each for nose, left and right: up, down, in motion or damaged) and
  at 0xcf65 and 0xd534 (to 0x4bea0: a bit for each sign from the top). The fire
  handles (+0x706, +0x722, +0x73e) get red stripes. READY, LATCH and DISCON
  never change in the game.
* The radar warning screen is ours (`add_contacts`). `struct vr_contact` is a
  line from the middle: angle, length, whether it has fired and whether it is
  locked on, which gives it a box. Lines turn between two steps of the game as
  the needles do. The runner (`get_contacts`) does as `FUN_100467a0`, which draws
  the screen (+0x14e8 of the panel), but without its whole pixels:
  * The aircraft has a list at +0x4d4 with +0x4d8 entries of 0x14 bytes: the
    object, when it was last seen (+4), length (+8, 255 is the edge), flags (+9)
    and the bearing (+0x12), from which the heading is taken.
  * Flags: 1 has fired, 2 is locked on, 0x20 is for the screen (after the PRI
    and GND buttons), 0x40 has us on its radar, 0x80 was seen.
  * Byte +0x4d2: 1 power, 4 PRI, 8 GND, 0x20 test. The test has six lines in the
    screen's object (+0x30), its time is at 0xbe9a8.
  * The colours are 0xf2, and 0xf4 for those that have fired and for the box.
  * The game's update draws the list and then brings it up to date (0xdedf), so
    that ours is one step newer than its own picture.
* White knobs that never move are in `GRIPS`.
* `add_surroundings` joins the panel with the walls and the rails: a round lip
  along the glare shield without the steps of its pixels, boards at both sides
  in the colour of the panel, and a seam at its edge.
* The back of the seat is left out in the game's own view to the rear.
* Stick, pedals and throttles (`add_held`, moved by the matrix `part`) stand as the game has them: signed
  bytes of the aircraft, roll +0x23c, pitch +0x23e, rudder +0x240, and one for
  each engine at +0x2c3 and +0x2d5. The autopilot moves some of them, too.
* Frames, walls, seat and controls are made of a few round shapes: `bar` (a
  profile with round corners along a line), `soft_box`, `turned_shape` and
  `tube`. The bow of the windscreen and that of the canopy are two hoops with a
  seal between them; the posts grow wider at both ends; the rail lies on a sill
  with hooks. These have a soft shine from the sun.
* Side consoles and seat are only to look at. The game has no instruments there.
* An eye of 2160x2160 takes 0.6 ms more on a Radeon RX 6700.
* Eyes are drawn with four samples per pixel (`vr-smooth-edges`), at no
  measurable cost there. The picture of the instruments has mipmaps.

The window shows it, too, while the headset is off (`cockpit = 0` or
`--cockpit-2d` for the game's own). It has the projection of the game's view. There the panel does not
lean: everything is where the game expects the mouse. The runner sends what
the instruments show through the pipe (`src/panel_frame.h`), about 1 kB.
The needles are missing only in that second panel, never in the game's own
picture. The window has four samples per pixel then. 1920x1080 takes 3.1 ms
instead of 1.9 ms on the same card.

### Verification and limits

Preview a fixed pose without a runtime using
`--vr-sim yaw,pitch,roll[,WxH][@right,up,back]` in degrees and, for the place of the
head, cm. Positive angles turn right, look up and tilt clockwise respectively.
The simulation uses 64 mm eye spacing, a 90° horizontal field of view
and square pixels. The optional size defaults to 864×864 per eye and
accepts up to 4096×4096. Both VR modes can save a side-by-side pair
with `--max-frames` and `--snapshot`.

```sh
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy \
  nix run .#a10cuba -- --mission 1 --vr-sim 35,-10,0,2160x2360 \
  --max-frames 55 --snapshot /tmp/a10-vr.bmp
```

CTest checks recentering, pose conversion, frustum coverage and mailbox
ownership. The Python stereo tests use both rendering paths with the local game
to check disparity of the canopy and instruments, a turn to the right
and the sharpness of the canopy edge at 2160×2360 per eye.
Monado's simulated HMD and null compositor exercised both EGL and GLX
with a shared GPU. Software GL under Xvfb could not import the runtime's
swapchain images here. With Monado the session was also switched off, on and
to auto repeatedly in flight and kept through a restart and a change of
mission, and the service was killed in flight.

**Not tested:** switching at run time with SteamVR and a real headset, and the
proximity sensor.

The headset path worked on hardware, and so did the canopy of the scene
renderer: no wobble. The blending between steps was only simulated. Live SteamVR resolution
changes, comfort, panel distance and aircraft scale still need hardware
testing. This path targets the main
single-window cockpit. The panel is flat, and with `--opengl`
and `--original` the world and canopy have the game's integer position
precision and move with each new pair. A fast turn can expose the edge of
the last image, except with the scene renderer, before the next one
arrives. With `--vr-sim`, moving the head
in 6 mm steps moves canopy and panel evenly, and an eye of 2160x2160 takes
about 1 ms on a Radeon RX 6700. Other view modes, targeting symbology and special
effects need more flight testing.

## Options for stereo

1. **Render twice in software** (prototype above). The span table and
   16-bit coordinates constrain resolution and FOV. Both eyes arrive at
   the game's frame rate, which limits head-tracking responsiveness.
2. **Capture the geometry and draw it in OpenGL**, the way Glide wrappers
   did. Hook the code where vertices are still in camera space, before the
   divide by z in `FUN_1003e820`. `FUN_1001c8c0` is too late: its points are
   already 2D. Send triangles with their palette index and haze level to
   GL, and draw each eye with its own matrix. That gives a depth buffer, any
   resolution, true stereo from a single simulation step, and head tracking
   applied at render time. Open risks:
   * It is not yet known whether every per-object draw function goes through
     a shared projection path.
   * Coplanar decals, such as runways on terrain, rely on draw order and will
     z-fight unless they get a depth bias from submission order.
3. **A full OpenGL rewrite.** This needs the `.db` geometry, LOD and colour
   formats fully decoded and every object's transform read from simulation
   state each frame. Sky, haze, effects and the 2D cockpit and HUD would all
   have to be redone. This is the long-term goal.

## TODO for the OpenGL renderer

- [ ] Fully reverse engineer and document the game's data formats.
  Mesh LODs, face lists, footer colours, the A-10 damage meshes, the
  control-surface vertex classes and the landing-gear parts are decoded
  (see [mission-format.md](mission-format.md)); `a10-model-viewer` draws
  individual meshes and static groups from a database or a mesh from an OBJ written by
  `tools/a10mesh.py`, with OpenGL ES 2 or desktop OpenGL 3.3.
  Still open: the live
  aircraft record (position, velocity, which damage mesh is installed) and
  the 2D cockpit resources.
- [ ] Rebuild the entire renderer in OpenGL. The [scene
  renderer](#scene-renderer) draws the world from sky to ground, the
  canopy and the HUD. Still to do:
  - [x] Needles of our own.
  - [x] Cockpit instruments: lamps and labels of the weapon stations of our own.
  - [x] The [small screen](#the-small-screen) with a camera of our own.
  - [x] Leave out the pixels of the panel for the cockpit in 3D.
  - [x] Infrared behind the glass of the HUD in a headset with the flat panel.
  - [x] Stick, pedals and throttles of the
    [cockpit in 3D](#the-cockpit-in-3d) that move.
- [x] Enhance atmospheric perspective with distance-dependent haze and
  colour.
