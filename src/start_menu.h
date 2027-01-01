/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_START_MENU_H
#define A10_START_MENU_H

#include <stdbool.h>

struct start_options {
    const char *data;           /* unpacked games */
    const char *game_dir;       /* A-10 Cuba! */
    const char *ui_dir;         /* its bitmaps */
    const char *importer;       /* a10import.py, or null */
    const char *const *find;    /* folders to search, null-terminated */
    bool search;                /* search them now if games are missing */
    const char *message;        /* why the last flight failed, or null */
};

struct start_choice {
    const char *theater;        /* null for A-10 Cuba! */
    int mission;                /* from 1 */
    bool plan;                  /* edit the flight paths first */
    const char *replay;         /* a recorded flight to show instead, or null */
};

/* Missions of A-10 Cuba! as they are listed, or "". */
const char *start_menu_title(int mission);

/* The briefing of a mission, to SDL_free, or null if there is none as text.
 * MISSION counts from 1 within THEATER, which is null for A-10 Cuba!. */
char *start_menu_briefing(const char *data, const char *ui_dir, const char *theater, int mission);

/* Runs in the window of app.h. CHOICE has the first selection. Returns 1 when
 * a mission was chosen and 0 to quit. */
int start_menu_run(const struct start_options *options, struct start_choice *choice);

#endif
