/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "screen_tiers.h"

#include <stdio.h>

static int failures;

#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

int main(void)
{
    unsigned w = 0, h = 0;
    CHECK(a10_screen_tier_exact(640, 480) == 0);
    CHECK(a10_screen_tier_exact(1152, 870) == 3);
    CHECK(a10_screen_tier_exact(800, 600) == -1);
    CHECK(a10_screen_tier_fit(320, 200) == 0);
    CHECK(a10_screen_tier_fit(1280, 720) == 1);   /* too short for 1024x768 */
    CHECK(a10_screen_tier_fit(1280, 800) == 2);
    CHECK(a10_screen_tier_fit(1280, 960) == 3);
    CHECK(a10_screen_tier_fit(3840, 2160) == 3);
    CHECK(a10_screen_parse("1024x768", &w, &h) && w == 1024 && h == 768);
    CHECK(!a10_screen_parse("1024", &w, &h));
    CHECK(!a10_screen_parse("x768", &w, &h));
    CHECK(!a10_screen_parse("1024x768z", &w, &h));
    return failures ? 1 : 0;
}
