/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PE32_HUD_H
#define A10_PE32_HUD_H

#include <stdint.h>

/* The marks of the head-up display, for scene_frame.h. The game draws them
 * with XOR into the picture and later erases them the same way. */

/* Watch the drawing functions of A10Sim.dll at IMAGE. CODE is executable
 * memory for this. -1 if the DLL is unknown. */
enum { PE32_HUD_CODE = 4096 };
int pe32_hud_install(uint8_t *image, uint8_t *code);
/* The game has just updated its instruments. Have it draw all marks that are
 * there again, twice, so that the picture stays the same. */
void pe32_hud_read(void);
/* Write what was read since the last call to OUT, which has ROOM words, and
 * its part of the HEAD of the message. VIEW is what the game drew it for, into
 * PIXMAP. Returns the number of words. */
uint32_t pe32_hud_write(uint32_t *head, uint32_t *out, uint32_t room, const uint8_t *view,
                        const uint8_t *pixmap);

#endif
