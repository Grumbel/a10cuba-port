/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PE32_PANEL_H
#define A10_PE32_PANEL_H

#include <stdint.h>
#include "vr_protocol.h"

/* The whole instrument panel. The game shows the upper or the lower part of
 * it and leaves the other instruments as they are. This is a second panel of
 * the game with all of them, outside of its screen. */

enum { PE32_PANEL_WIDTH = 1152, PE32_PANEL_HEIGHT = 1206 };    /* largest art */

/* -1 if the DLL at IMAGE is unknown. */
int pe32_panel_install(uint8_t *image);
/* Around each update of the game's own PANEL. WANTED: update ours, too.
 * NEEDLES: leave them out of our picture and make a list of them. */
void pe32_panel_before(const uint8_t *panel);
void pe32_panel_after(const uint8_t *panel, int wanted, int needles);

struct pe32_panel_view {
    int width, height;
    int top;                    /* the first row that the game shows */
    int down;                   /* its view is this much lower than the upper one */
    int glass;                  /* whether the HUD has its glass */
    int needle_count;
    const struct vr_needle *needles;
    short switches[VR_SWITCHES], horizon[VR_HORIZON];
    int drums[VR_DRUMS];
    short controls[VR_CONTROLS];
    struct vr_lamps lamps;
    struct vr_contact contacts[VR_CONTACTS];
};
/* The result of the last update. 0 if there is none. */
int pe32_panel_get(struct pe32_panel_view *view);
/* Whether the game has drawn over the view, which begins beside our panel. Same
 * MASK as below. */
int pe32_panel_has_marks(const uint8_t *mask, uint32_t width, uint32_t height, uint32_t margin);
/* Put what the game shows, PIXELS and MASK in a frame of the given size, with
 * MARGIN columns beside the panel, over a copy of ours in TO and KIND. Returns
 * the rows of the result, or 0 if there is no panel of ours that fits. */
uint32_t pe32_panel_merge(const uint8_t *pixels, uint32_t pitch, const uint8_t *mask,
                          uint32_t width, uint32_t height, uint32_t margin,
                          uint8_t *to, uint8_t *kind);

#endif
