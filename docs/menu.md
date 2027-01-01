# In-game menu

**Pause**, **Alt+M** or **Start** (or Guide) on a gamepad opens and closes the
port's own menu, on the start screen, the Tactical Map, the weapons screen and in
flight. F11 and F12 were not free: they select weapon stations. Esc opens
the Tactical Map, or this menu in a network arena, which has no map.

| Entry | |
|---|---|
| Continue | |
| Save..., Load... | the [saved states](savestates.md) of this flight; Alt+S and Alt+L for a quick one |
| Tactical map | the [map of the running mission](tactical-map.md#during-a-mission), also Esc and Alt+T |
| Return to the cockpit | while watching another unit |
| Graphics | full screen (also Alt+Enter), 3D view OpenGL or original, cockpit in 3D or original, shadows true or flat, vsync |
| Sound | volume, mute |
| Controls | keys, gamepad layout, [stick sensitivity](gamepad.md#mapping), [help while LB or RB is held](gamepad.md#mapping), connected gamepad |
| Headset | [off, on or auto](renderer-vr.md#switching-while-the-game-runs), what the window shows (Ctrl+M), size of flat screens, recenter (Ctrl+R) |
| Restart the mission | with the same weapons |
| Edit flight paths (and restart) | the [Tactical Map](tactical-map.md) before the mission |
| Choose another mission | the start screen |
| Quit | |

Entries that end a flight have to be selected twice, and so has a state that is
to be replaced or deleted. A saved state is loaded at once.

Settings apply at once and are kept in `a10cuba/config` in the XDG config
directory (`--config-dir`, `--show-paths`). The headset setting is not kept.
Command line options are for one run and are not written.

## Panels around the menu

To the left of the menu is how to play, after the game's manual (`GAME.HLP`): take
off, each kind of weapon, missiles, waypoints, landing. To the right is the
gamepad's layout, from the table in `src/gamepad_map.h`, and below the keys.
Buttons look like those of the connected gamepad; without one, how to play names
the keys. `src/panels.c` draws them.

The window shows them from 1215x620 pixels on. In a smaller or narrower one, such as
4:3 at 1024x768, the menu has the window for itself. In the headset they are
always there, turned towards the eyes.

## Pausing

The original has no pause besides its map, which the port does not show. The host sends option 1
(`src/host_input.h`); the runner then waits after the current frame with its
clock stopped, so the game does not notice. Held keys are released first, and
sound that is already queued is dropped. When a setting changes the picture, or
the headset has just been switched on, the runner draws a single frame under
the menu.
