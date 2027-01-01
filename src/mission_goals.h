/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_MISSION_GOALS_H
#define A10_MISSION_GOALS_H

#include "live_map.h"

#include <stdbool.h>
#include <stdint.h>

/* How far a running mission is, after the victory tests of the simulator. See
 * docs/live-map.md. */

enum goal_kind {
    GOAL_NEEDED,                /* the mission is won with all of these */
    GOAL_EITHER,                /* or with one of these */
    GOAL_LIMIT                  /* lost when it gets to NEEDED; 0: only worth knowing */
};

struct mission_goal {
    const char *name;
    enum goal_kind kind;
    int done, needed;
};

enum { GOALS_LIMIT = 4 };

/* The goals at the start of a report (enum live_head). Returns their number, 0
 * if the mission has none. */
int mission_goals(const uint32_t *head, struct mission_goal goals[GOALS_LIMIT]);

bool mission_goal_done(const struct mission_goal *goal);

/* How many of *TOTAL are accomplished. Those of which one is enough count as
 * one. */
int mission_goals_done(const struct mission_goal *goals, int count, int *total);

/* LIVE_SCENARIO of a mission as the menu lists it: ENTRY counts from 1 in
 * A-10 Cuba!'s list (training first) if THEATER is null, otherwise within
 * "germany" or "redflag". Returns 0 for one without goals. */
uint32_t mission_goals_scenario(const char *theater, int entry);

/* What wins the mission and what loses it, before it is flown, as sentences.
 * *LOSE is null if nothing does. Returns false if the mission has no goal. */
bool mission_goals_describe(uint32_t scenario, const char **win, const char **lose);

#endif
