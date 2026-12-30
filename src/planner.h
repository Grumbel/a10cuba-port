/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PLANNER_H
#define A10_PLANNER_H

#include <SDL3/SDL.h>
#include <stdbool.h>

/* The Tactical Map (docs/tactical-map.md). Null and 0 are the defaults. */
struct planner_options {
    const char *file;           /* mission database to start from */
    const char *output;         /* write the plan here (plan.db) */
    const char *terrain;        /* found next to FILE */
    const char *mission;        /* position in the file, from 1, or a name */
    const char *unit;           /* select this unit */
    bool all;                   /* show undiscovered enemies */
    int limit;                  /* offer only the first missions */
    const char *input;          /* scripted clicks and keys, for tests */
    const char *snapshot;       /* save a BMP and return */
};

/* Returns the position of the mission to fly, 0 when left, -1 on failure. */
int planner_run(SDL_Renderer *renderer, const struct planner_options *options);

#endif
