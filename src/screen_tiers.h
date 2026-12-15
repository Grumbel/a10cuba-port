/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_SCREEN_TIERS_H
#define A10_SCREEN_TIERS_H

/* The screen sizes A10Sim.dll can lay out (FUN_1003ccb0, the siminfo+0xf6
 * callback): the four Macintosh monitor sizes it has cockpit art for. Any
 * other screen is clamped to the tier below it. Header-only so that both the
 * SDL host and the freestanding runner can use it. */
struct a10_screen_tier {
    unsigned width, height;
};

#define A10_SCREEN_TIER_COUNT 4

static const struct a10_screen_tier a10_screen_tiers[A10_SCREEN_TIER_COUNT] = {
    {640, 480}, {832, 624}, {1024, 768}, {1152, 870}};

/* Index of the tier that is exactly WIDTH x HEIGHT, or -1. */
static inline int a10_screen_tier_exact(unsigned width, unsigned height)
{
    int i;
    for (i = 0; i < A10_SCREEN_TIER_COUNT; i++) {
        if (a10_screen_tiers[i].width == width &&
            a10_screen_tiers[i].height == height) {
            return i;
        }
    }
    return -1;
}

/* Largest tier that fits into WIDTH x HEIGHT; the smallest one if none fits. */
static inline int a10_screen_tier_fit(unsigned width, unsigned height)
{
    int i, best = 0;
    for (i = 0; i < A10_SCREEN_TIER_COUNT; i++) {
        if (a10_screen_tiers[i].width <= width &&
            a10_screen_tiers[i].height <= height) {
            best = i;
        }
    }
    return best;
}

/* Parse "WIDTHxHEIGHT"; returns 1 on success. */
static inline int a10_screen_parse(const char *s, unsigned *width,
                                   unsigned *height)
{
    unsigned w = 0, h = 0;
    if (*s < '0' || *s > '9') {
        return 0;
    }
    while (*s >= '0' && *s <= '9') {
        w = w * 10 + (unsigned)(*s++ - '0');
    }
    if (*s != 'x' && *s != 'X') {
        return 0;
    }
    s++;
    if (*s < '0' || *s > '9') {
        return 0;
    }
    while (*s >= '0' && *s <= '9') {
        h = h * 10 + (unsigned)(*s++ - '0');
    }
    if (*s) {
        return 0;
    }
    *width = w;
    *height = h;
    return 1;
}

#endif
