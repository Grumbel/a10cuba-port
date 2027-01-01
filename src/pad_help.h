/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PAD_HELP_H
#define A10_PAD_HELP_H

#include "menu.h"

/* What the gamepad does while LB or RB is held, over the flight: its buttons as
 * pictures, left and right where they are on the gamepad. No SDL here. */

struct pad_labels {
    /* A, B, X and Y by place (gamepad_map.h): letters, or x o s t for the
     * cross, circle, square and triangle of Sony. */
    char face[4];
    const char *lb, *rb, *lt, *rt, *back;
};
extern const struct pad_labels pad_labels_xbox, pad_labels_sony, pad_labels_nintendo;

/* Adds to a picture of the menu's size and leaves the middle free. */
void pad_help_draw(uint32_t pixels[MENU_WIDTH * MENU_HEIGHT * MENU_SCALE * MENU_SCALE],
                   bool lb, bool rb, const struct pad_labels *labels);

#endif
