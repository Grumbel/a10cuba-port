/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "stereo.h"

#include <stdio.h>

#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); return 1; } } while (0)

int main(void)
{
    int offset;
    CHECK(a10_parse_eye_offset("-128", &offset) && offset == -128);
    CHECK(a10_parse_eye_offset("-1", &offset) && offset == -1);
    CHECK(a10_parse_eye_offset("0", &offset) && offset == 0);
    CHECK(a10_parse_eye_offset("16", &offset) && offset == 16);
    CHECK(a10_parse_eye_offset("+128", &offset) && offset == 128);
    CHECK(!a10_parse_eye_offset("-129", &offset));
    CHECK(!a10_parse_eye_offset("129", &offset));
    CHECK(!a10_parse_eye_offset("4294967296", &offset));
    CHECK(!a10_parse_eye_offset("", &offset));
    CHECK(!a10_parse_eye_offset("-", &offset));
    CHECK(!a10_parse_eye_offset("--2", &offset));
    CHECK(!a10_parse_eye_offset("16px", &offset));

    CHECK(a10_eye_component(0x4000, 16) == 16);
    CHECK(a10_eye_component(-0x4000, 16) == -16);
    CHECK(a10_eye_component(0, 16) == 0);
    CHECK(a10_eye_component(0x2d41, 0) == 0);
    CHECK(a10_eye_component(0x2d41, 16) == 11);
    CHECK(a10_eye_component(-0x2d41, -16) == 11);
    CHECK(a10_eye_component(0x2000, -1) == -1);
    CHECK(a10_eye_component(0x2000, 1) == 1);
    return 0;
}
