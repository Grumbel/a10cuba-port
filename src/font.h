/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_FONT_H
#define A10_FONT_H

#include <stdint.h>

/* B612, made for the displays of aircraft cockpits. It is part of the program
 * and drawn at the size it is needed. No SDL here; text.h draws with SDL. */

enum font_face { FONT_PLAIN, FONT_BOLD, FONT_MONO, FONT_FACES };

/* The TrueType file of a face. */
const unsigned char *font_file(enum font_face face);
/* The next character of UTF-8 text. */
unsigned font_next(const char **text);
/* Width in pixels at SIZE pixels per em. */
float font_width(enum font_face face, float size, const char *text);
/* From the middle of the capitals down to the baseline. */
float font_drop(float size);

/* Add TEXT to a picture of premultiplied RGBA bytes, beginning at X with the
 * capitals centred on Y. COLOR is 0xAABBGGRR. */
void font_print(uint32_t *pixels, int width, int height, float x, float y, float size,
                enum font_face face, const char *text, uint32_t color);

#endif
