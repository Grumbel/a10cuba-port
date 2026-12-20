/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_STEREO_H
#define A10_STEREO_H

/* Per-eye distance from the centre in integer camera units. The default
 * deliberately exaggerates parallax for the desktop experiment. */
#define A10_EYE_OFFSET 16
#define A10_MAX_EYE_OFFSET 128

static inline int a10_parse_eye_offset(const char *s, int *offset)
{
    int n = 0;
    int negative = *s == '-';
    if (negative || *s == '+') {
        ++s;
    }
    if (!*s) {
        return 0;
    }
    while (*s) {
        if (*s < '0' || *s > '9') {
            return 0;
        }
        n = n * 10 + (*s++ - '0');
        if (n > A10_MAX_EYE_OFFSET) {
            return 0;
        }
    }
    *offset = negative ? -n : n;
    return 1;
}

/* Project along the Q14 world-to-view matrix's first row. Round both
 * directions symmetrically, including diagonals at small separations. */
static inline int a10_eye_component(short right, int offset)
{
    int product = right * offset;
    return (product + (product < 0 ? -8192 : 8192)) / 16384;
}

#endif
