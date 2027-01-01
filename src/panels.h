/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PANELS_H
#define A10_PANELS_H

#include "menu.h"

/* Help with pictures of the gamepad's buttons: the panels around the menu, and
 * what LB and RB do while they are held, over the flight. No SDL here. */

enum panel {
    PANEL_LEFT,             /* how to play */
    PANEL_RIGHT,            /* gamepad */
    PANEL_BOTTOM,           /* keyboard */
    PANEL_COUNT
};
enum {
    PANEL_BOTTOM_HEIGHT = 130,      /* MENU_WIDTH wide; the others MENU_SIDE_WIDTH and MENU_HEIGHT */
    HELD_WIDTH = 122                /* of the help for LB and RB */
};

struct pad_labels {
    /* A, B, X and Y by place (gamepad_map.h): letters, or x o s t for the
     * cross, circle, square and triangle of Sony. */
    char face[4];
    const char *lb, *rb, *lt, *rt, *back;
};
extern const struct pad_labels pad_labels_xbox, pad_labels_sony, pad_labels_nintendo;

/* GAMEPAD: whether the player has one, or how to play names keys. */
void panel_draw(enum panel panel, uint32_t *pixels, const struct pad_labels *labels, bool gamepad);
/* The buttons on the left (0) or right (1) while LB or RB is held, at the
 * bottom of a picture of the size of a side panel. They take HELD_WIDTH at its
 * inner edge, next to the menu's place. */
void panel_draw_held(int side, uint32_t *pixels, bool lb, bool rb, const struct pad_labels *labels);

#endif
