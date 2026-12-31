/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* Lettering of the instrument panel: ours is where it should be, and the old
 * one goes away without touching anything else. */

#include "cockpit_ink.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(X) do { if (!(X)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #X); return 1; } } while (0)

static int covered(const unsigned char *ink, float x, float y)
{
    return ink[(int)(y * 4) * COCKPIT_INK_WIDTH + (int)(x * 4)];
}

static int check_wipe(int width, int height)
{
    enum { PANEL = 0xff505050, WHITE = 0xffffffff, YELLOW = 0xff20ffff, FACE = 0xff404040 };
    const float art = (float)width / 1152, shift = cockpit_art_shift(width);
    uint32_t *p = malloc((size_t)width * (size_t)height * sizeof *p);
    CHECK(p);
#define AT(X, Y) p[(int)(((Y) + shift) * art) * width + (int)((X) * art)]
    for (int i = 0; i < width * height; ++i) p[i] = PANEL;
    /* The clock has a mark, HUD MODE a stroke, and there are others beside. */
    for (float y = 712; y < 852; y += 0.5f) for (float x = 160; x < 298; x += 0.5f)
        if ((x - 229) * (x - 229) + (y - 781.5f) * (y - 781.5f) < 68 * 68) AT(x, y) = FACE;
    for (float x = 170; x < 220; x += 0.4f) {
        AT(x, 781.5f) = WHITE;
        AT(x, 519.5f) = WHITE;
        AT(x, 480) = WHITE;
        AT(x, 524) = YELLOW;
    }
    AT(10, 600) = 0;
    cockpit_ink_wipe(p, width, height);
    for (int again = 0; again < 2; ++again) {
        for (float x = 175; x < 215; x += 1) {
            CHECK(AT(x, 519.5f) == PANEL || AT(x, 519.5f) == YELLOW);
            CHECK(AT(x, 480) == WHITE);
            CHECK(AT(x, 524) == YELLOW);
        }
        CHECK(AT(190, 781.5f) == FACE);
        CHECK(AT(10, 600) == 0);
        /* Darker at the edge, once only. */
        unsigned edge = AT(229, 714) & 255;
        CHECK(edge < 0x40 && edge > 0x10);
        cockpit_ink_wipe(p, width, height);
        CHECK((AT(229, 714) & 255) == edge);
    }
#undef AT
    free(p);
    return 0;
}

int main(void)
{
    unsigned char *ink = cockpit_ink_draw();
    CHECK(ink);
    /* The lines for 12, 3, 6 and 9 of the clock, and nothing between them. */
    CHECK(covered(ink, 228.7f, 718) > 200);
    CHECK(covered(ink, 292, 781.3f) > 200);
    CHECK(covered(ink, 228.7f, 845) > 200);
    CHECK(covered(ink, 165, 781.3f) > 200);
    CHECK(covered(ink, 210, 770) == 0);
    /* Height 5 and 2.6: a long and a short line. */
    CHECK(covered(ink, 796.5f, 775 + 70) > 200);
    CHECK(covered(ink, 796.5f + 76.8f, 775 + 4.8f) > 200);
    CHECK(covered(ink, 796.5f + 69.9f, 775 + 4.4f) == 0);
    /* The radar screen: a ring, a line at 90 degrees, and nothing between. */
    CHECK(covered(ink, 377.5f, 587.5f - 54.4f) > 150);
    CHECK(covered(ink, 377.5f + 78, 587.5f) > 150);
    CHECK(covered(ink, 377.5f + 45, 587.5f) == 0);
    /* The frame around the weapons. */
    CHECK(covered(ink, 145, 910) > 200);
    free(ink);
    return check_wipe(1152, 1206) || check_wipe(1024, 1066) || check_wipe(640, 670);
}
