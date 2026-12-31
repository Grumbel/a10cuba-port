/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PE32_PANEL_H
#define A10_PE32_PANEL_H

#include <stdint.h>

/* The whole instrument panel. The game shows the upper or the lower part of
 * it and leaves the other instruments as they are. This is a second panel of
 * the game with all of them, outside of its screen. */

enum { PE32_PANEL_WIDTH = 1152, PE32_PANEL_HEIGHT = 1206 };    /* largest art */

/* -1 if the DLL at IMAGE is unknown. */
int pe32_panel_install(uint8_t *image);
/* Around each update of the game's own PANEL. WANTED: update ours, too. */
void pe32_panel_before(const uint8_t *panel);
void pe32_panel_after(const uint8_t *panel, int wanted);

struct pe32_panel_view {
    int width, height;
    int top;                    /* the first row that the game shows */
    int down;                   /* its view is this much lower than the upper one */
    const uint8_t *pixels, *mask;       /* mask: live_frame.h */
};
/* The result of the last update. 0 if there is none. */
int pe32_panel_get(struct pe32_panel_view *view);

#endif
