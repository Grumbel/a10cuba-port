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
    a10_screen_for_window(1152, 870, &w, &h);
    CHECK(w == 1152 && h == 870);                  /* exact tier */
    CHECK(a10_cockpit_margin(w, h) == 0);
    a10_screen_for_window(1280, 960, &w, &h);
    CHECK(w == 1160 && h == 870);                 /* 4:3 at the 870 tier */
    CHECK(a10_cockpit_margin(w, h) == 4);
    a10_screen_for_window(1280, 720, &w, &h);
    CHECK(w == 1112 && h == 624);                 /* 16:9 at the 624 tier */
    CHECK(a10_cockpit_margin(w, h) == 140);
    a10_screen_for_window(1920, 1080, &w, &h);
    CHECK(w == 1552 && h == 870);
    CHECK(a10_cockpit_margin(w, h) == 200);
    a10_screen_for_window(1161, 870, &w, &h);
    CHECK(w == 1168 && h == 870);                 /* round outwards */
    CHECK(a10_cockpit_margin(w, h) == 8);
    a10_screen_for_window(1366, 768, &w, &h);
    CHECK(w == 1368 && h == 768);
    CHECK(a10_cockpit_margin(w, h) == 172);
    a10_screen_for_window(5120, 870, &w, &h);
    CHECK(w == A10_SCREEN_MAX_WIDTH && h == 870);  /* span table limit */
    a10_screen_for_window(700, 900, &w, &h);
    CHECK(w == 640 && h == 480);                   /* portrait: tier fit */
    /* Resizing retains this mission's art, even across tier boundaries.
     * Each crop and the fixed backing surface agree on hit-test X. */
    CHECK(a10_view_width(1920, 1080, h) == 856);
    CHECK(a10_view_width(800, 900, 870) == 1152);
    CHECK(a10_view_width(5000, 1, 480) == A10_SCREEN_MAX_WIDTH);
    for (unsigned x = 640; x < 3400; x += 7) {
        unsigned width = a10_view_width(x, 960, 870);
        CHECK(width % 8 == 0 && width >= 1152 && width <= A10_SCREEN_MAX_WIDTH);
        if (width != A10_SCREEN_MAX_WIDTH) CHECK(width * 960 >= x * 870);
        if (width != 1152) CHECK((width - 8) * 960 < x * 870);
        unsigned inset = (A10_SCREEN_MAX_WIDTH - width) / 2;
        unsigned margin = a10_cockpit_margin(A10_SCREEN_MAX_WIDTH, 870);
        CHECK(a10_cockpit_mouse_nx((int)inset + 315, A10_SCREEN_MAX_WIDTH, margin) ==
              a10_cockpit_mouse_nx(315, width, a10_cockpit_margin(width, 870)));
    }
    /* A click on the centred art matches the same point on the tier
     * itself. The old divisor (half the wide window) pulled it inward. */
    {
        unsigned margin = a10_cockpit_margin(1544, 870);
        int ax;
        CHECK(margin == 196);
        for (ax = 0; ax <= 1152; ax += 64) {
            CHECK(a10_cockpit_mouse_nx((int)margin + ax, 1544, margin) ==
                  a10_cockpit_mouse_nx(ax, 1152, 0));
        }
        CHECK(a10_cockpit_mouse_nx(369, 1544, 0) !=
              a10_cockpit_mouse_nx(369, 1544, margin));
    }
    CHECK(a10_cockpit_mouse_nx(320, 640, 0) == 0);
    CHECK(a10_cockpit_mouse_nx(0, 640, 0) == -127);
    CHECK(a10_screen_parse("1024x768", &w, &h) && w == 1024 && h == 768);
    CHECK(!a10_screen_parse("1024", &w, &h));
    CHECK(!a10_screen_parse("x768", &w, &h));
    CHECK(!a10_screen_parse("1024x768z", &w, &h));
    return failures ? 1 : 0;
}
