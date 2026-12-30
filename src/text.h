/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_TEXT_H
#define A10_TEXT_H

#include "font.h"

#include <SDL3/SDL.h>

/* Text on an SDL renderer, in its current draw colour. Sizes and places are in
 * the renderer's logical units; the glyphs are made for the pixels these cover,
 * so they stay sharp at any scale. Y is the middle of the capitals. */
void text_draw(SDL_Renderer *renderer, float x, float y, float size, enum font_face face,
               const char *text);
float text_width(float size, enum font_face face, const char *text);

/* Break TEXT into lines of at most WIDTH and draw ROWS of them from line FIRST
 * on, LINE units apart. Returns the number of lines the whole text takes. */
int text_wrap(SDL_Renderer *renderer, const char *text, float x, float y, float width,
              float size, float line, int first, int rows);

#endif
