/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#undef NDEBUG
#include "briefing.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 40, HEIGHT = 40 };
static unsigned char ink[WIDTH * HEIGHT];

static void draw(int x, int y, const char *const rows[7])
{
    for (int j = 0; j < 7; ++j)
        for (int i = 0; rows[j][i]; ++i) ink[(y + j) * WIDTH + x + i] = rows[j][i] == '#';
}

static void expect(const char *text)
{
    char *found = briefing_read(ink, WIDTH, HEIGHT);
    assert(found ? text && !strcmp(found, text) : !text);
    free(found);
}

int main(void)
{
    static const char *const h[] = {"##....", ".#....", ".###..", ".#..#.", ".#..#.", ".#..#.",
                                    "######"};
    static const char *const e[] = {"", "", ".###..", "#...#.", "#####.", "#.....", ".###.."};
    expect(NULL);                   /* an empty picture */
    draw(3, 2, h);
    draw(9, 2, e);
    draw(23, 2, h);
    expect("he h");
    draw(4, 16, e);                 /* the next line, without tall letters */
    draw(10, 16, e);
    expect("he h ee");
    draw(4, 33, h);                 /* cut off, but complete; a new paragraph */
    expect("he h ee\n\nh");
    ink[35 * WIDTH + 30] = 1;       /* no such character */
    expect(NULL);
    return 0;
}
