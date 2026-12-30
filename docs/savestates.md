# Saved states

**Save...** and **Load...** in the [menu](menu.md) list the saved states of the
flight, the newest first, with time, mission and a picture. Saving in place of
an old state and deleting one (Delete, X on a gamepad) ask first. **Alt+S** and
**Alt+L** save and load at once; this quick save has a place of its own. F5 and
F9 were not free, they select weapon stations.

States stay in memory. You can still load them after the mission has ended or
from the game's mission list, but they are gone when you restart the mission
from the menu, go to the start screen or quit. There is room for 32; each
takes about 10 MB.

The Mac game cannot save missions either; see [live-map.md](live-map.md#saving-a-mission).

## How it works

The runner forks between two frames (`save_state` in `src/pe32_native.c`). The
copy is the saved state: it holds the memory of the game and the simulator, the
DirectDraw surfaces, sounds, timers and views, and waits on a socket. To load,
the host ends the running game and sends the copy's process number. All copies
wait on this socket; they look at the number and leave it there if it is not
their own. The copy first forks again, so that the state can be loaded more than once, and goes on.

What is outside of the process needs care:

- **Pipes.** The host empties the frame and sound pipes, the copy the input
  pipe. Since the copy keeps the pipes open, the host asks for the exit status
  to notice the end of the game.
- **Clock.** The time in between is subtracted, as for the pause.
- **Open files.** Both processes share the read positions, so they are noted
  and set again.
- **Headset.** The host resets the shared mailbox.
- **Keys.** They are released before saving. The host sends window size,
  options and gamepad again after loading.

The host is a subreaper (`PR_SET_CHILD_SUBREAPER`), so a copy whose parent has
been ended is its own child. The runner ignores `SIGCHLD`, so nothing is left
of a deleted copy. A copy ends when the host does.

States that last beyond the program would need the same memory addresses and
handles in a new process. They are not planned.
