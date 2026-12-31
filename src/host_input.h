/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_HOST_INPUT_H
#define A10_HOST_INPUT_H

/* Records {type, a, b, c} of 32-bit words that the SDL host writes to the
 * runner's --input-fd. */
enum host_input {
    INPUT_KEY = 1, INPUT_MOVE = 2, INPUT_BUTTON = 3,
    INPUT_JOY_AXIS = 4, INPUT_JOY_BUTTON = 5, INPUT_JOY_PRESENT = 6,
    INPUT_UI_RESULT = 7,    /* answer to a native screen (ui_layout.h) */
    INPUT_SCREEN = 8,       /* size of the window in pixels, per eye */
    INPUT_OPTION = 9,       /* a: enum host_option, b: its value */
    INPUT_LIVE_DATA = 10,   /* {type, word, word, word} for the next order */
    INPUT_LIVE_ORDER = 11   /* {type, order | words << 8, unit, value} (live_map.h) */
};

enum host_option {
    OPTION_PAUSE = 1,       /* 1: stand still after the current frame, 0: go on,
                             * 2: draw one frame, then stand still */
    OPTION_POLYGONS = 2,    /* 1: stream polygons (--opengl), 0: draw in software,
                             * 2: stream the world as well (scene_frame.h) */
    OPTION_MAP = 3,         /* send reports for the live map */
    OPTION_SAVE = 4,        /* keep a copy of the game */
    OPTION_COCKPIT = 5,     /* with OPTION_POLYGONS 2: send the instruments, too
                             * (panel_frame.h) */
    OPTION_SPEED = 6,       /* the clock runs so many times as fast, for replays */
    OPTION_HIDDEN = 7       /* the window does not show the flight, but what the
                             * headset does */
};

/* From the runner: {STATE_MESSAGE, its own process if it was just loaded or 0,
 * the process with the saved copy or 0}. docs/savestates.md */
#define STATE_MESSAGE 0xa10f0006u

#endif
