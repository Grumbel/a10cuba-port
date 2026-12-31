/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com> */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef COCKPIT_INK_H
#define COCKPIT_INK_H

#include <stdint.h>

/* Four times the largest art, 1152x1206. */
enum { COCKPIT_INK_WIDTH = 4608, COCKPIT_INK_HEIGHT = 4824 };

/* A byte for each pixel, how much of it has ink. To be freed, NULL if there is
 * no memory. */
unsigned char *cockpit_ink_draw(void);

/* The game has four sizes of the art. All parts of the smaller ones are some
 * rows lower than in the largest, or higher. In rows of the largest. */
float cockpit_art_shift(int width);

/* Removes what cockpit_ink_draw() has from the game's picture, of any size. */
void cockpit_ink_wipe(uint32_t *pixels, int width, int height);

/* In cockpit_gl.c: strokes of a letter, pairs of -4 to 4 and -6 to 6. 98 lifts
 * the pen, 99 ends. NULL if there is none. */
const signed char *cockpit_glyph(char c);

#endif
