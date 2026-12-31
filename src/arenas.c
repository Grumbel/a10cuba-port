/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "arenas.h"

#include <stddef.h>

#define ALONE "\n\nThis is one of the arenas for network games. You are alone in it: " \
    "there are no opponents and nothing to win. You start in the air, at one of " \
    "twelve places.\n\nThe arena is 16 by 16 miles. Outside it the world turns red, and " \
    "a mile further the engines stop."

static const struct {
    const char *title, *briefing;
} arenas[ARENA_COUNT] = {
    {"Mesa Madness", "Desert and mesas, as in Arizona and Nevada." ALONE},
    {"Blown Away", "Open sea and strong wind, with an aircraft carrier in each corner." ALONE},
    {"Pillar Fight", "Pillars and monoliths, thousands of feet high. Fly between them." ALONE},
    {"Space Hogs", "Asteroids, far away from Earth." ALONE},
};

const char *arena_title(int index)
{
    int arena = arena_of(index);
    return arena < 0 ? NULL : arenas[arena].title;
}

const char *arena_briefing(int index)
{
    int arena = arena_of(index);
    return arena < 0 ? NULL : arenas[arena].briefing;
}
