# Native UI reconstruction

Goal: replace the game's MFC dialogs (main menu, mission list, weapon
loadout, mission map and pause screen) with native screens assembled from the
original bitmaps, without emulating the Windows GUI.

`tools/extract_ui_assets.py A10Cuba.exe --out data/ui` writes every `DIB`
resource as `data/ui/bmp/NAME.bmp` and the dialog templates as
`data/ui/dialogs.json` (units: dialog units, about 1.5 px horizontally and
2 px vertically at the game's 640x480 layout; the backgrounds are bitmaps).
The output is copyrighted and stays in the ignored `data/` directory.

## Dialogs (resource type 5)

| ID | Screen | Notable controls |
| --- | --- | --- |
| 102 | Main menu | MAINMISSION, MAINNET (5), MAINPREF (4), MAINCREDIT (6), MAINQUIT (1136); background bitmap 109-class (`MAINQUITA` strip) |
| 185 | Mission list | list 3 (owner-drawn), MISWEAPONS 1057, MISMAP 1058, MISCANCEL 2, MISOK 1, preview/briefing static 1096 |
| 188 | Weapon loadout | 11 station combos 1025-1035, comments 1122, WEPDEFLOAD 1005, WEPUNLOAD 1004, WEPLOAD 1117, WEPSAVE 1116, fuel static, WEPOK/WEPCANCEL |
| 186 | In-game mission map (Esc) | MAPRELOAD 1020, ENDMISSION 1055, MAPOK 1, map static 1120 |
| 219 | Pause/score screen | RESUME 1087, RELOAD 1020, ENDMISSION 1055 |
| 224 | Map only | MISMAPOK, map static 1120 |
| 190-193 | Preference pages | Combat, Sounds, Graphics, Controls (Device radios 1124/1054/1126) |
| 217 | Message box | MESYES/NO/ABORT/RETRY/IGNORE/OK/CANCEL |

## Bitmaps

- Full-screen 640x480 backgrounds: `109` main menu, `140` weapons, `141`
  network, `142` missions, `143` scores, `198`/`210` plain panels, `229`
  logo, `121` credits.
- Buttons come in `NAME` + `D`/`F`/`U` (down/focus/up) variants, for example
  `MISOKD`, `WEPLOADU`.
- The mission list is one strip: `MISLISTDS` (normal) and `MISLISTSELDS`
  (selected), 16 titles of 271x17 px side by side. `MISDESC0-15` (286x295)
  are the pre-rendered briefing texts, `MISSMLMAP1` the 272x187 overview and
  `MISMAP0-15` (608x408) the full mission maps; `MAPWIN`/`MAPLOSE` are the
  end-of-mission variants.
- Weapons: `WEPSTAnDS`/`WEPSTAnSELDS` are 15 px high name strips per station
  type, `WEP0-17` (229x277) the weapon pictures, `WEPDESCDS` the 18 matching
  descriptions side by side, `WEPFUELBAR*` the fuel gauge.
- `.lod` files in `LoadOuts/` hold the default loadout and briefing text.

## Plan

1. Boundary: the runner already recognises dialogs by template ID in
   `CreateDialogIndirectParam`. Replace each recognised ID with a native
   screen drawn into the game's surface (or a host overlay), and hand the
   result back through the messages the game code expects (`LB_GETCURSEL`,
   combo selections, `WM_COMMAND` with the button ID).
2. Mission list first (replaces the `LB_GETCURSEL` workaround), then the
   loadout screen, then the Esc map and pause screen.
3. Unknowns to resolve by tracing the game's dialog procedures: how the
   loadout is read back (station combos, fuel, `.lod` save/load) and how the
   map screen is told which mission to draw.

## Status

**Mission screen** (dialog 185): replaced by the start screen
(`src/start_menu.c`), see `docs/launcher.md`. The runner answers the dialog
with the mission from its command line.

**Weapons loadout** (dialog 188): native, opened from the start screen
(Weapons button, `W`, gamepad LB). Findings:

- `LoadOuts/*.lod` header: 11 bytes of global weapon ids (one per station,
  symmetric 1 2 3 4 5 6 5 4 3 2 1 pylon types), a little-endian dword of fuel
  in pounds, then an MFC CString (`0xff`, u16 length) with the briefing text.
- Global weapon ids match `WEPDESCDS`/`WEP0-17`: 0 empty, 1 AIM-9L, 2 ALQ-119,
  3-5 AGM-65B/D/E, 6 AGM-88A, 7 Hellfire, 8 HVR pod, 9 Durandal, 10 Mk82,
  11 Snakeye, 12 Mk82 Paveway, 13 Mk83, 14 Mk83 Paveway, 15 Mk84,
  16 Mk84 Paveway, 17 Mk20.
- Each pylon type shows a subset in the order of its `WEPSTAnDS` strip
  (212x15 entries); the combo item index is the strip entry.
- The dialog edits an object at `0x461d50`: ids from `+4`, fuel at `+0x10`. The
  simulator gets its address when a mission starts. The runner writes there
  instead of answering the dialog (`--loadout`).
- The constructor of that object (`0x417680`) has a set of its own (Sidewinder,
  AGM-65B, Mk82, 2000 lb). Missions flew with it before the port passed the
  `.lod` file of the mission. What the original does without a visit to the
  weapons screen has not been checked.
- Verified in flight: the HUD names the chosen weapon of a station, and none
  after Unload. No copy of the fuel was found in the simulator's memory, so it
  may have no effect. It is shown but not editable; LOAD/SAVE are
  not implemented. The quantities come from the table at `0x45cbd8`.

**In-flight Esc map** (dialog 186, `ui_pause_map_screen`, screen id 3):
native screen with the `144` frame, the `MISMAP<n>` bitmap and the
MAPRELOAD / ENDMISSION / MAPOK (Resume) buttons. Keys: Left/Right switch the
button, Space presses it (action on release), Enter acts at once, Esc asks to
end the mission; a native Yes/No box (the text is string 6000) guards End
Mission. Dragging on the map shows the compass heading; no distance because
the map scale is unknown.

How it is wired:

- Esc makes the game create modeless dialog 186 and run its own PeekMessage
  loop (no frames, no GetMessage). `pause_dialog_poll` in `pe32_wnd.c` asks the
  host for screen 3 from that loop and translates the answer.
- The game's own Resume (`OnOK`, 0x40fca0) compares `FromHandle(GetFocus())`
  with its button members, which this emulation never attaches (no
  `GetDlgItem`/`SetWindowLong` calls happen in `WM_INITDIALOG`). Resume is
  therefore done by calling the game's routine 0x419cd0 (this = the global at
  0x45da40, argument 1) directly. Reload and End Mission post `WM_COMMAND`
  with 1020 / 1055, which the game handles normally.
- `IsDialogMessageA` is implemented for the original dialogs (arrows/Tab move
  focus, Space and Enter activate, Esc cancels) and `PeekMessage` now polls
  input, so the keyboard works there too.
- After End Mission the host ends the runner and shows the start screen. A
  second mission in the same process crashes inside A10Sim.dll (0x1000e380
  reads an unset object table).
- Once a mission is decided, `MAPWIN` or `MAPLOSE` (`MAPTWIN`, `MAPTLOSE` in
  training) lies over the map, with black as the transparent colour. The state
  is at `+0x48` of the object at `0x45c3e8`: 1 won, -1 lost. The runner adds
  it to its request (`UI_RESULT_WON`, `UI_RESULT_LOST`). Tested by writing
  the state into a running game; the sounds of the original are not played.
- Dialog 219 (pause/score, RESUME 1087) is not handled natively yet.
