/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_SCREEN_TIERS_H
#define A10_SCREEN_TIERS_H

/* The screen sizes A10Sim.dll can lay out (FUN_1003ccb0, the siminfo+0xf6
 * callback): the four Macintosh monitor sizes it has cockpit art for. Any
 * other screen uses the art of the tier below it (centred horizontally by
 * the runner on screens wider than 4:3), while the 3D view fills the whole
 * screen. Header-only so that both the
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

/* Widest screen the DLL's span filler can handle (its jump table covers
 * span lengths below 2048). */
#define A10_SCREEN_MAX_WIDTH 2040u

/* Game screen for a window of WIDTH x HEIGHT. A window wider than 4:3 gets
 * the tallest tier that fits, widened to the window's aspect (Hor+), so the
 * 3D view fills it; any other window gets the largest tier that fits. */
static inline void a10_screen_for_window(unsigned width, unsigned height,
                                         unsigned *screen_width,
                                         unsigned *screen_height)
{
    int tier = a10_screen_tier_fit(width, height);
    unsigned w = a10_screen_tiers[tier].width;
    unsigned h = a10_screen_tiers[tier].height;
    if (height > 0 && width * 3 > height * 4) {
        int i;
        for (i = 0; i < A10_SCREEN_TIER_COUNT; i++) {
            if (a10_screen_tiers[i].height <= height) {
                tier = i;
            }
        }
        h = a10_screen_tiers[tier].height;
        w = (h * width / height) & ~7u;
        if (w > A10_SCREEN_MAX_WIDTH) {
            w = A10_SCREEN_MAX_WIDTH;
        }
        if (w < a10_screen_tiers[tier].width) {
            w = a10_screen_tiers[tier].width;
        }
    }
    *screen_width = w;
    *screen_height = h;
}

/* Centre the cockpit in a fitted game screen. The largest tier is
 * 1152x870, eight pixels narrower than a 4:3 rectangle at that height.
 * Screen and art widths are multiples of eight, so the margin is a
 * multiple of four pixels. */
static inline unsigned a10_cockpit_margin(unsigned screen_width,
                                          unsigned screen_height)
{
    int tier = a10_screen_tier_fit(screen_width, screen_height);
    unsigned art_width = a10_screen_tiers[tier].width;
    return screen_width > art_width ? (screen_width - art_width) / 2 : 0;
}

/* Cockpit click rectangles are stored in 640x480 pixels and normalized
 * with (x - 320) * 127 / 320 (FUN_1000ebf0). A tier that fills the window
 * scales the same way as the mouse, which uses half the window. On a wide
 * screen the art is narrower and centred, so X must be divided by half the
 * art width (the window half-width minus the margin). Y already matches:
 * the art uses the full height. Returns the -127..127 X the hit test
 * compares. Division truncates toward zero, as the game's idiv does. */
static inline int a10_cockpit_mouse_nx(int x, unsigned screen_width,
                                       unsigned margin)
{
    int center = (int)(screen_width >> 1);
    int art_half = center - (int)margin;
    if (art_half <= 0) {
        art_half = center;
    }
    if (art_half <= 0) {
        return 0;
    }
    return (int)(((long long)(x - center) * 127) / art_half);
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
