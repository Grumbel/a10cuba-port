/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_DEBRIEF_H
#define A10_DEBRIEF_H

#include "flight.h"

#include <SDL3/SDL.h>
#include <stdint.h>

enum debrief_action {
    DEBRIEF_CONTINUE,   /* back to the start menu (or quit if there is none) */
    DEBRIEF_RETRY,      /* fly the mission again */
    DEBRIEF_QUIT        /* window was closed or quit requested */
};

/* Show statistics and outcome after the player ends a mission.
 * THEATER may be null for A-10 Cuba!; SCENARIO is LIVE_SCENARIO or 0. */
enum debrief_action debrief_run(SDL_Renderer *renderer, const char *title,
                                const char *theater, uint32_t scenario,
                                const struct flight_summary *summary);

#endif
