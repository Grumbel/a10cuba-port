# A-10 Cuba! Linux port

Run the original 32-bit Windows game on x86-64 Linux with the
[experimental SDL3 runner](#play-with-the-native-runner-experimental)
or the [isolated Wine launcher](#run-the-original-game-in-wine).
Both paths require your own game files.

## Status

**Works**

- Playing the original game under Wine via the launcher; see [launcher notes](docs/launcher.md) and [Wine baseline](docs/wine-baseline.md).
- Extracting your own disc image into ignored local data (`scripts/extract-disc.sh`).
- Inspecting PE resources and imports (`tools/pe_resources.py`, `tools/pe32_imports.py`).
- Playing missions with the native i386 runner and SDL3, including an [experimental OpenGL flight renderer](#opengl-flight-renderer).
- Displaying extracted indexed bitmaps with the SDL3 probe (`a10-bitmap-viewer`).
- Reading the mission databases (`Missions/*.db`) with `tools/a10db.py`, and dumping a whole database to text with `tools/a10export.py` (symbols, colours, every node, placements, tokens and mesh LODs). The format is documented in [docs/mission-format.md](docs/mission-format.md); `.lod` loadouts are in [docs/ui-reconstruction.md](docs/ui-reconstruction.md).
- Converting the databases of the Mac game A-10 Attack! to the same layout with `tools/a10mac.py`. See [docs/mac-attack.md](docs/mac-attack.md) for the Mac files, the Tactical Map and emulation options.
- Flying the Germany, Red Flag and Quick Start missions of A-10 Attack! in the native port as well as A-10 Cuba! itself. `nix run .#a10cuba` opens a [start screen](docs/launcher.md) that says which game files are needed and unpacks them.
- Flying the four [network arenas](docs/arenas.md) alone, among them Space Hogs with its asteroids: "Network arenas" on the start screen, or `--mission 17` to `20`.
- Editing flight paths on a [Tactical Map](docs/tactical-map.md) before a mission, from the start screen, the menu or with `nix run .#a10cuba -- --plan`, and giving friendly aircraft new waypoints or watching other units while it runs (Alt+T).
- [Replays](docs/recordings.md): the last flights are recorded and listed on the start screen.
- Saving the state of a mission and [going back to it](docs/savestates.md) (Alt+S, Alt+L).
- Its own screens use the B612 fonts (`share/fonts`, SIL Open Font License 1.1).
- An [in-game menu](docs/menu.md) for graphics, sound, the headset and other missions, in the same window as everything else.
- Running A-10 Attack! in Basilisk II with `nix run .#a10attack-basilisk`. It needs your own Mac ROM and a System 7 disk; see [the setup steps](docs/mac-attack.md#running-it-in-basilisk-ii).
- Viewing individual meshes and [static scenes with terrain](#view-a-mission-scene) in OpenGL ES 2 or OpenGL 3.3, and extracting OBJ/MTL with `nix run .#a10mesh`.
- Unit tests for the Python tools and launcher (`python3 -m unittest discover -s tests -v`). Some integration tests also run when local game files are available.

**Incomplete or untested**

- The launcher and surrounding UI are unfinished and have had little testing beyond basic runs.
- Wine support is x86-64 Linux only and needs a graphical display.
- The native runner still uses the original EXE and simulation DLL. Some Windows APIs are stubs.
- The mission format is only partly understood (position units and axes, mission-to-`missN` mapping, some tokens; `.dmo`/`.rec` are input logs, see [docs/recordings.md](docs/recordings.md)). Every byte of the six shipped databases is claimed by the reader. Mesh LOD geometry, footer colours, the A-10 damage meshes and the landing gear are decoded; see [docs/mission-format.md](docs/mission-format.md).
- `tools/a10export.py` writes a text dump. That text cannot be loaded back into the game. The Tactical Map writes `.db` files, but only changes flight paths.

## Reference material

- [Original A-10 Cuba! keyboard shortcuts](A-10-Cuba-keyboard-shortcuts.md)
- [Gamepad setup and flight controls](docs/gamepad.md)
- [Flight, cockpit, and combat glossary](GLOSSARY.md)
- [Reverse-engineering and decompilation glossary](docs/GLOSSARY.md)
- [Native x86 execution and SDL3 replacement plan](docs/native-runtime-plan.md)
- [Renderer, resolution, FOV and VR notes](docs/renderer-vr.md)

## Development environment

Install Nix with flakes enabled, then run `nix develop` from this directory. The shell supplies SDL3, stb, C/C++ build tools, binary inspection tools, Python, and 7-Zip. Ghidra can be used separately to inspect the executable and DLL. Run `python3 -m unittest discover -s tests -v` to run the Python tests.

## View a mission scene

With the disc extracted, open the harbor on the campaign terrain.

```sh
missions=data/disc/A-10Cuba/Missions
nix run .#a10-model-viewer -- "$missions/CubaModels.db" --group HARBOR \
    --terrain "$missions/CubaTerrain.db"
```

Try `AIR_1` for an airfield or `miss0` for a whole mission. Use
`--list-groups` on a database to find more names. Omit `--terrain` to
isolate the group, or open `CubaTerrain.db --group TCUBA` for the terrain
alone. A bare mesh name such as `a10` opens the single-model browser.

Drag left to orbit, drag right to pan a scene, scroll to zoom and press
`R` to reset. `C` toggles culling and `W` toggles wireframe. Use
`--snapshot OUT.bmp` to save a view or `--software` for the CPU renderer.
Scenes show static database placements. Mission scripts and the flight
simulation do not run in the viewer.

## Native PE32 execution bootstrap

This is the beginning of a **direct native x86** execution path, distinct from
the existing Wine reference run and SDL3 bitmap viewer. The freestanding
Linux/i386 runner can map two PE32 modules, apply their base relocations,
resolve named/ordinal exports, and bind imports between supplied modules
without a 32-bit C library. Minimal `LoadLibraryA`/`GetProcAddress`/
`GetModuleHandleA` shims can find **preloaded** DLLs. Basic single-thread
`Tls*`, last-error, and Linux-backed private-heap functions now support CRT
bootstrap experiments. The heap adapter implements six functions used by both
original game modules, but **does not** reproduce Windows heap reservation,
threading, or structured-exception semantics.
Early process/CRT imports (`GetCommandLineA`, `GetStartupInfoA`,
`GetModuleFileNameA`, environment-string access and process/thread pseudo-
handles) also have a **single-thread bootstrap implementation**. It uses an
empty guest environment, not a real Windows process environment. Linux module
paths are presented to the game as `C:\<filename>`.
Six additional original EXE imports implement native byte-string copy/append/
length and atomic 32-bit increment/decrement; locale-aware string comparisons
and Windows exception handling remain unimplemented.
Single-threaded recursive critical-section bookkeeping also supports four
functions imported by both game modules, without pretending to provide actual
cross-thread mutual exclusion.
Seven standard-handle functions provide a Linux syscall-backed bridge for
inherited stdin/stdout/stderr and synchronous reads/writes, including Win32
file-type classification and last-error handling. `CreateFileA`, `GetFileSize`
and `SetFilePointer` additionally support ordinary **read-only game data**
under the EXE's directory. `GetFullPathNameA` supplies a lexical virtual
`C:\` directory rooted at that game-data directory, with buffer sizing and
file-part pointers. File APIs accept both relative paths and those virtual
`C:\` paths, resolve ASCII filename case when an exact Linux open fails, and
reject symlinks and `..` path components. File creation, writes, sharing
semantics, overlapped I/O and a Win32 console remain unsupported. `GetFileTime` and
`GetFileInformationByHandle` report native file metadata in Win32 structures;
creation time is approximated by the last modification time and the virtual
volume serial number is currently zero. `FindFirstFileA`, `FindNextFileA` and
`FindClose` enumerate regular files and directories with case-insensitive
ASCII `*`/`?` filename matching, including Win32's extensionless `*.*` rule.
Search directories also resolve ASCII filename case. When a directory contains
two names that differ only by case, an exact spelling wins; an ambiguous
non-exact lookup fails. Symlinks, non-ASCII case folding, 8.3 aliases and
extended DOS wildcard semantics are not emulated. Other Windows drives,
UNC paths and process-wide current-directory changes are unsupported.
The game launcher supplies an SDL host for rendering, input and sound.
The [native runtime plan](docs/native-runtime-plan.md) describes the
bootstrap and remaining work.

On x86-64 Linux, Nix can compile the freestanding i386 bootstrap and run its
current inspection mode. It needs no 32-bit libc or SDL3, but the kernel must
support execution of 32-bit x86 ELF files. The proprietary game binaries are
**not** included in the Nix build: extract your own disc to the ignored
`data/disc/A-10Cuba/` directory first.

```sh
nix build .#a10cuba-native         # Compile the static Linux/i386 loader
nix run .#a10cuba-native           # Map and inspect the EXE and simulation DLL
nix run .#a10cuba-native -- --link  # Check import binding

# Override the default extracted-data directory:
A10_CUBA_DATA_DIR=/path/to/A-10Cuba nix run .#a10cuba-native

# Or pass explicit images/options to the native loader:
nix run .#a10cuba-native -- /path/to/A10Cuba.exe /path/to/A10Sim.dll
```

The default mapping command only inspects the images. For interactive
play, use `nix run .#a10cuba`.

```sh
./scripts/build-native-pe32.sh
python3 -m unittest discover -s tests -v

# Requires your own locally extracted original disc files:
python3 tools/pe32_imports.py data/disc/A-10Cuba/A10Cuba.exe
python3 tools/pe32_imports.py data/disc/A-10Cuba/A10Sim.dll --json
python3 tools/pe32_imports.py data/disc/A-10Cuba/A10Sim.dll --exports
./build/a10-pe32-native data/disc/A-10Cuba/A10Cuba.exe data/disc/A-10Cuba/A10Sim.dll
# Bind imports without running the entry point
./build/a10-pe32-native data/disc/A-10Cuba/A10Cuba.exe data/disc/A-10Cuba/A10Sim.dll --link
```

The original game is 32-bit code. Most kernels for x86-64 run it directly
(`CONFIG_IA32_EMULATION`). Where one does not, the SDL host starts the runner
through `qemu-i386`, which takes about four times as long to draw; `--qemu` and
`--no-qemu` choose by hand. The import
scanner is host-Python and needs neither 32-bit support nor Wine.

## Play with the native runner (experimental)

`nix run .#a10cuba` plays the original binaries without Wine, in the i386
runner with an SDL3 window. The first run needs your disc:

```sh
nix run .#a10cuba -- --iso /path/to/game.iso   # or --disc DIR, first run only
nix run .#a10cuba -- --fullscreen              # desktop size and aspect
nix run .#a10cuba -- --screen 1920x1080        # a window of that size
nix run .#a10cuba -- --help                    # all options
```

Resize or maximise the window during a mission. A wider window shows
more scenery on either side of the centred cockpit. `--screen` sets the
initial window size. The game picks the largest cockpit art that fits
(640×480, 832×624, 1024×768 or 1152×870) and scales it for the rest
of the mission. Tall windows and views beyond the game's 2040-column
limit have black bars to keep the instruments in proportion. See
[the viewport notes](docs/renderer-vr.md#resizing-in-flight).

### Menu

**Pause**, **Alt+M** or **Start** on a gamepad opens the menu on every
screen. The game stands still behind it. It switches full screen, the 3D
view, volume and the headset at once, shows the controls, restarts the
mission and leads to the flight paths and other missions without a new
window. See [the menu notes](docs/menu.md).

### OpenGL flight renderer

```sh
nix run .#a10cuba -- --mission 1 --screen 1920x1080             # OpenGL
nix run .#a10cuba -- --original --mission 1 --screen 1920x1080  # as in 1996
```

Where OpenGL 3.3 is available, the new renderer (`--new-renderer`) is the
default. The menu switches between them in flight. The port draws terrain,
buildings, vehicles, shadows and effects from their meshes, always in full
detail and with its own depth, culling and lighting. The simulation only
says what is where. Sky, ground, canopy and HUD are the port's own, too. See the [notes](docs/renderer-vr.md#scene-renderer).

The new renderer also has a cockpit in 3D with the look of the original. It is
the default on the monitor and in the headset. For the game's own instrument
panel on the monitor choose **Graphics > Cockpit > original** in the menu
(**Alt+M**) or start with `--cockpit-2d`.

Aircraft, vehicles, buildings and trees throw true shadows, on the ground and on each other.
**Graphics > Shadows > flat** or `--flat-shadows` brings back the game's own, which only
aircraft have: their outline from above, however they roll.

`--opengl` ("OpenGL" in the menu) draws the polygons that the game selects
instead. All three work in the headset as well.

Press **3** for chase view and **1** to return to the cockpit. OpenGL 3.3
projects and clips the live scenery and aircraft at the window's pixel
resolution, using the camera coordinates before the game rounds depth.
The simulation selects visible faces, colours and drawing order.
On desktop and in VR, distant terrain and aircraft fade towards blue
in daylight and towards the current sky colour at dusk, at night and
at dawn. Press **N** to advance the clock by half an hour. Nearby
objects keep their original colours. OpenGL draws the 3D world down
both sides of the panel on wide screens. The game still draws the
instruments and HUD at the cockpit art resolution. See the
[rendering notes](docs/renderer-vr.md#desktop-opengl-flight).

`--opengl` insists on OpenGL and
stops with an error without it. `--stereo` and `--eye-offset` always use the
software renderer.

### Experimental side-by-side stereo

```sh
nix run .#a10cuba -- --mission 1 --stereo           # parallel viewing
nix run .#a10cuba -- --mission 1 --eye-offset -16   # cross-eye viewing
nix run .#a10cuba -- --mission 1 --eye-offset 0     # compare both draws
```

`--eye-offset` enables stereo and accepts integers from −128 to 128. The
magnitude moves each eye away from the centre in game camera units.
`--stereo` defaults to 16 for visible depth. Negative values swap the
images. Look at the hangar through the HUD in training mission 1.

The default window is 1280×480 with two 640×480 views. `--screen` sets
the whole window size. The world has parallax, while the panel, HUD
and canopy stay at screen depth.

### Experimental OpenXR flight

Start your OpenXR runtime, then choose **Headset → VR Headset** in the menu:

| Setting | Effect |
|---|---|
| off | The window only. No OpenXR session exists |
| on | The headset shows the game |
| auto | The headset shows the game while you wear it, otherwise the window does |

You can switch at any time, also in the middle of a flight. If it does not
work, the menu says why and the game goes on in the window. The setting is
not kept for the next start. `--vr` and `--vr-auto` start with the headset on
and stop with an error if there is none. The start screen, lists and the
Tactical Map appear on a screen in front of you.

The cockpit uses the runtime's local origin and heading. You can look
in any direction at startup. Press **Ctrl+R** in flight to recenter
position and heading manually. The headset controls the view.
Fly with the usual keyboard, mouse or gamepad. OpenXR supplies eye spacing and
projections, so use `--vr` separately from `--stereo` and `--eye-offset`.

Press **Ctrl+M** or use the menu to cycle the desktop window through the 2D
cockpit, left eye, right eye and both eyes side by side. Choose the
initial view with `--vr-mirror 2d|left|right|both`. The headset defaults
to a 2D desktop and `--vr-sim` defaults to both eyes.

```sh
nix run .#a10cuba -- --vr --vr-mirror left --mission 1
```

Adjust the per-application resolution in SteamVR. The game follows the
recommended size for each eye and prints `OpenXR eye targets` when it
changes. If the runtime only updates its recommendation on launch,
restart the game. The world and canopy render at up to 4096×4096 per
eye including a border for head movement.

For a headset-free preview looking 35° right and 10° down at 2160×2160
per eye, run

```sh
nix run .#a10cuba -- --vr-sim 35,-10,0,2160x2160 --mission 1
```

See [OpenXR setup and limitations](docs/renderer-vr.md#openxr-flight)
for NixOS runtime selection, testing and rendering details.

## Run the original game in Wine

On x86-64 Linux, run from this repository directory:

```sh
nix run .#a10cuba-wine
```

On first run, the launcher uses `data/disc/` if it has been extracted, or the original ISO in the parent workspace directory. To use a different image or an extracted disc, supply one explicitly:

```sh
nix run .#a10cuba-wine -- --iso /path/to/game.iso
nix run .#a10cuba-wine -- --disc /path/to/extracted-disc
```

The launcher extracts or copies the required files at runtime and runs the original Windows executable with the pinned Wine package; the ISO is not added to the Nix store. Game files are installed under `${XDG_DATA_HOME:-$HOME/.local/share}/a10cuba-wine/game/`. The Wine prefix, private home, and writable working directory are under `${XDG_STATE_HOME:-$HOME/.local/state}/a10cuba-wine/`. The working directory links to installed files, with separate writable loadout copies; new files created there remain in state. Changes made through a link to an existing installed asset affect the data copy.

Subsequent runs reuse existing files; source arguments only affect initial setup. Wine’s private home and XDG directories prevent its default Documents links from pointing to the user’s home. The launcher disables Wine Mono and Gecko for this game to avoid their optional first-run installers. It also initializes missing game sound-event mappings in the isolated Wine registry; see [Wine sound notes](docs/wine-sound.md).

The game runs inside a Wine virtual desktop window, initially 1024×768. Wine may resize that window when the game changes display mode. Set `A10_CUBA_DESKTOP_SIZE=1280x800` before the command to choose a different initial size. The first run may take a while while Wine initializes. Wine needs a graphical display, and its prefix may include personal game state. This launcher supports x86-64 Linux; it does not provide an emulation layer for other CPU architectures.

## Native bitmap probe

The SDL3 probe displays an extracted BMP resource; it is an asset and rendering test, not the game. From `nix develop`, build it and run the tests:

```sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
python3 -m unittest discover -s tests -v
```

After extracting the disc, extract a bitmap and view it (press Escape to close):

```sh
python3 tools/pe_resources.py data/disc/A-10Cuba/A10Cuba.exe --type DIB --name BADGES --extract data/badges.bmp
./build/a10-bitmap-viewer data/badges.bmp
```

The extractor refuses to overwrite an existing output. For a headless rendered snapshot, run `SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software ./build/a10-bitmap-viewer data/badges.bmp --snapshot data/rendered.bmp`. The snapshot command overwrites its output if it exists. For indexed BMPs the probe copies pixels into a pitch-aware 8-bit surface, applies the source palette, and converts to RGBA32 when uploading to an SDL texture. It does not yet reproduce the complete DirectDraw interface or run simulation code.

## Extract the disc

Provide your own game disc image. The copy used for reverse engineering is
preserved across chats in the user's ChatGPT Library at
`/A-10 Cuba/A10-Cuba-original-disc.iso.zst` (Zstandard-compressed ISO). Once
restored locally, decompress it and extract the disc:

```sh
mkdir -p data/original
zstd -d /path/to/A10-Cuba-original-disc.iso.zst -o data/original/A10-Cuba-original-disc.iso
./scripts/extract-disc.sh data/original/A10-Cuba-original-disc.iso
```

Alternatively, with a supplied ISO in the workspace parent directory, run:

```sh
./scripts/extract-disc.sh
# Or specify another image:
./scripts/extract-disc.sh /path/to/game.iso
```

The script extracts the entire ISO to `data/disc/`, verifies key files, and refuses to overwrite an existing extraction. This local directory is ignored by Git. The game executable and data are directly available on the disc; installation is not necessary for inspection. Installation or configuration may still be needed to run the original game.

- `data/disc/A-10Cuba/A10Cuba.exe` — game executable.
- `data/disc/A-10Cuba/A10Sim.dll` — simulation DLL.
- `data/disc/A-10Cuba/Missions/`, `Media/`, and `LoadOuts/` — game data.
- Other disc files, including the installer and DirectX redistributables, remain under `data/disc/`.

## Initial findings

The supplied ISO has SHA-256 `a122877d2353ee8540011dc4c47f8a3daf495f5fe5001f660e194f8ff69ad366`. Its executable and simulation DLL are PE32 i386 binaries, dated March 1997 in their PE headers. The executable imports `DDRAW.dll`, `DSOUND.dll`, `DPLAY.dll`, and other Windows libraries; the simulation DLL imports `KERNEL32.dll` and `USER32.dll`. Inspect imports with `objdump -p data/disc/A-10Cuba/A10Cuba.exe`. Imports alone do not establish how much code is assembly or the full scope of the port.

An older Wine installation may exist in `../install-old/` on the user's
machine but is not required in a fresh checkout. Keep original game files
and extracted assets out of commits.

Further Ghidra findings and reproduction instructions are in [docs/binary-investigation.md](docs/binary-investigation.md).

Detailed simulation call-site and DirectDraw initialization notes are in [docs/interface-tracing.md](docs/interface-tracing.md).

For an isolated Wine startup baseline, see [docs/wine-baseline.md](docs/wine-baseline.md).

Graphics and surface call-site notes are in [docs/graphics-tracing.md](docs/graphics-tracing.md).
