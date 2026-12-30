/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_BRIEFING_H
#define A10_BRIEFING_H

#include <stdbool.h>

/* Read the text of a briefing picture (MISDESC*.bmp): a byte for each pixel,
 * nonzero for ink. Returns a string to free, or null if any part of it is not
 * known; then show the picture. */
char *briefing_read(const unsigned char *pixels, int width, int height);

#endif
