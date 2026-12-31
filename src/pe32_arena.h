/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PE32_ARENA_H
#define A10_PE32_ARENA_H

#include "pe32_win32.h"

/* Lets A10Cuba.exe start its network arenas without a network game. Returns
 * -1, and changes nothing, if the image is not the known one. */
int pe32_arena_install(pe32_u8 *image, pe32_u32 size);
/* Prepare the image for a mission list index from 0 (arenas.h). Returns the
 * row of the game's own list that starts it. */
int pe32_arena_select(int index);

#endif
