/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PLANNER_H
#define A10_PLANNER_H

#include "live_map.h"

#include <SDL3/SDL.h>
#include <stdbool.h>

/* A running mission, for the live map. */
struct planner_live {
    /* The newest report, or null if there is none since the last call. Sets
     * *ENDED when the flight is over. */
    const uint32_t *(*report)(size_t *words, int *units, bool *ended);
    void (*order)(enum live_order order, uint32_t unit, uint32_t value, const uint32_t *words,
                  size_t size);
    /* Let the mission stand still. */
    void (*pause)(bool on);
    /* What the simulator shows, or null before the first picture. */
    SDL_Texture *(*picture)(void);
    /* End the flight, or fly the mission from its start. */
    void (*finish)(bool restart);
    bool paused;                /* at the start */
};

/* The Tactical Map (docs/tactical-map.md). Null and 0 are the defaults. */
struct planner_options {
    const char *file;           /* mission database to start from */
    const char *output;         /* write the plan here (plan.db) */
    const char *terrain;        /* found next to FILE */
    const char *mission;        /* position in the file, from 1, or a name */
    const char *unit;           /* select this unit */
    bool all;                   /* show undiscovered enemies */
    char *(*briefing)(int mission);     /* text to SDL_free, or null */
    int briefing_offset;        /* from the position in the file to that number */
    const char *kind;           /* what the title calls a mission */
    int first;                  /* offer LIMIT missions after this many */
    int limit;                  /* 0: all */
    const char *input;          /* scripted clicks and keys, for tests */
    const char *snapshot;       /* save a BMP and return */
    const struct planner_live *live;    /* show this instead of the plan */
};

/* Returns the position of the mission to fly, 0 when left, -1 on failure. */
int planner_run(SDL_Renderer *renderer, const struct planner_options *options);

#endif
