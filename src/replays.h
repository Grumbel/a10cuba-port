/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_REPLAYS_H
#define A10_REPLAYS_H

#include "loadout.h"
#include "replay_log.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* Recorded flights, in "replays" of the user's data directory. Each flight is
 * recorded; the last REPLAYS_RECENT stay, and those the player keeps.
 * docs/recordings.md */
enum { REPLAYS_RECENT = 10, REPLAYS_LIMIT = 200, REPLAY_SHORTEST = 100 /* steps */ };

struct replay_log {
    uint32_t *words;            /* REPLAY_WORDS for each entry */
    size_t count, room;         /* in entries */
    uint32_t steps;
    bool joystick;              /* the game had one, not the mouse */
    unsigned width, height;     /* of the game's screen at the start */
    int result;                 /* 1 won, -1 lost, 0 neither */
    bool differs;               /* a replay did not match */
};

struct replay {
    char path[4096];
    char title[48], theater[16];    /* no theater: A-10 Cuba! */
    int mission;                    /* the runner's list entry */
    bool has_loadout, planned;      /* with its own flight paths: PATH.db */
    struct loadout loadout;
    time_t when;
    bool kept;
    struct replay_log log;          /* only replay_load fills in the words */
};

/* Look at the directory; the newest first. */
void replays_refresh(void);
int replays_count(void);
struct replay *replays_get(int index);      /* or null */
int replays_find(const char *path);         /* or -1 */

/* Read a replay with its log. Returns false after a message in SDL_GetError. */
bool replay_load(const char *path, struct replay *replay);
void replay_log_free(struct replay_log *log);
/* Replace what comes after the first FIRST entries. Returns false if there are
 * fewer or no memory is left. */
bool replay_log_put(struct replay_log *log, size_t first, const uint32_t *words, size_t count);

/* Write a new one and remove the oldest. PLAN is a copy of the flown database
 * or null. */
bool replay_save(struct replay *replay, const char *plan);
bool replay_keep(int index, bool keep);
bool replay_delete(int index);
void replay_plan_file(const struct replay *replay, char *path, size_t size);
/* "3:20" */
void replay_time(uint32_t steps, char *text, size_t size);

#endif
