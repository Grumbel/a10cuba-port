/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_ARENAS_H
#define A10_ARENAS_H

/* The four network arenas of A-10 Cuba!, flown alone. They follow the 16
 * missions in the list. See docs/arenas.md. */
enum {
    ARENA_FIRST = 16,           /* list index from 0; --mission 17 */
    ARENA_COUNT = 4,
    ARENA_GROUP = 14,           /* the first is "net14" in CubaNetModels.db */
    ARENA_ROW = 4               /* the game starts them in place of Airstrike */
};

/* Which arena a list index from 0 is, or -1. */
static inline int arena_of(int index)
{
    return index >= ARENA_FIRST && index < ARENA_FIRST + ARENA_COUNT ? index - ARENA_FIRST : -1;
}

/* Title and description of a list index, or null if it is no arena. */
const char *arena_title(int index);
const char *arena_briefing(int index);

#endif
