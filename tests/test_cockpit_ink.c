/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* Lettering of the instrument panel: it is where it should be. */

#include "cockpit_ink.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(X) do { if (!(X)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #X); return 1; } } while (0)

static int covered(const unsigned char *ink, float x, float y)
{
    return ink[(int)(y * 4) * COCKPIT_INK_WIDTH + (int)(x * 4)];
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
    return 0;
}
