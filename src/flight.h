/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_FLIGHT_H
#define A10_FLIGHT_H

#include "live_map.h"
#include "loadout.h"
#include "replays.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Outcome and goal counts of the flight that has just ended. */
struct flight_summary {
    bool ended_by_user;         /* ended via End Mission / menu, not quit, restart or crash */
    bool has_report;            /* received at least one LIVE_REPORT */
    uint32_t report[LIVE_HEAD]; /* header of the last LIVE_REPORT */
    uint32_t steps;             /* simulator steps flown */
};

struct flight_options {
    const char *runner;         /* a10-pe32-native */
    enum { QEMU_IF_NEEDED, QEMU_NEVER, QEMU_ALWAYS } qemu;
    const char *game_dir;       /* A10Cuba.exe and A10Sim.dll */
    void (*title)(int mission, char *text, size_t size);    /* or null */
    char *(*briefing)(int mission);     /* to SDL_free; or null */
    const char *ui_dir;         /* bitmaps for the in-flight map, or null */
    int mission;                /* list entry from 1 */
    const struct loadout *loadout;  /* or null for the game's own */
    struct replay_log *record;  /* to fill in, or null */
    const struct replay_log *replay;    /* to show instead of a flight, or null */
    struct flight_summary *summary;     /* to fill in when the flight ends, or null */
    int eyes, eye_offset;       /* 2 for --stereo */
    int max_frames;             /* tests: stop after so many, 0: never */
    const char *snapshot;       /* tests: save the last one */
};

/* Run the original game in the window of app.h until it ends or app.request
 * is set. *MISSION is the list entry flown last. Returns false, with a
 * reason for the player in SDL_GetError, if it did not work. */
bool flight_run(const struct flight_options *options, int *mission);

#endif
