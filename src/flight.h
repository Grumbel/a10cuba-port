/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_FLIGHT_H
#define A10_FLIGHT_H

#include <stdbool.h>
#include <stddef.h>

struct flight_options {
    const char *runner;         /* a10-pe32-native */
    bool use_qemu;
    const char *game_dir;       /* A10Cuba.exe and A10Sim.dll */
    void (*title)(int mission, char *text, size_t size);    /* or null */
    const char *ui_dir;         /* native mission and weapons screens, or null */
    int mission;                /* list entry from 1, or 0 for the list */
    bool keep_loadout;          /* with the weapons of the last flight */
    bool cancel_leaves;         /* Cancel in the mission list ends the flight */
    int eyes, eye_offset;       /* 2 for --stereo */
    int max_frames;             /* tests: stop after so many, 0: never */
    const char *snapshot;       /* tests: save the last one */
};

/* Run the original game in the window of app.h until it ends or app.request
 * is set. *MISSION is the list entry flown last. Returns false, with a
 * reason for the player in SDL_GetError, if it did not work. */
bool flight_run(const struct flight_options *options, int *mission);

#endif
