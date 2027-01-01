/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PAD_KEYS_H
#define A10_PAD_KEYS_H

#include "gamepad_map.h"

#include <stdbool.h>

/* Turns buttons and the right stick of a gamepad into keys of the game, with
 * the layers of gamepad_map.h. No SDL here; flight.c feeds it. */

enum { PAD_STEPS = 64, PAD_STATIONS = 11 };

struct pad_keys {
    /* Set by the owner. */
    void (*key)(unsigned vk, bool down);
    void (*rudder)(int value);          /* -32768 to 32767 */
    void (*open_map)(void);
    void (*notice)(const char *text);
    bool empty[PAD_STATIONS];           /* stations to skip */

    bool lb, rb;
    bool other;                         /* something was pressed with both */
    unsigned long long both;            /* when both went down */
    unsigned held[GP_BUTTON_COUNT];     /* what each button that is down does */
    unsigned long long again[GP_BUTTON_COUNT];  /* when to repeat it */
    int stick_x, stick_y;
    bool stick_out, stick_lb, stick_rb; /* the layer it had when it left the centre */
    int view, station, release;         /* the last ones, 1 for the first, or 0 */

    /* Keys on their way. The game sees only the last key event of each of its
     * steps, and looks at Shift and Alt when it handles a key, which is later
     * than the key itself. So they all go one by one, with time between. */
    struct { unsigned vk; bool down; } steps[PAD_STEPS];
    int first, count;
    unsigned long long now, last;       /* milliseconds */
};

/* Call this all the time; the others count from the last call. */
void pad_keys_tick(struct pad_keys *p, unsigned long long now);
void pad_keys_press(struct pad_keys *p, int button, bool down);
/* The right stick, each -32768 to 32767. */
void pad_keys_stick(struct pad_keys *p, int x, int y);
/* All buttons and keys up, at once, and once more one by one. */
void pad_keys_release(struct pad_keys *p);
/* The keyboard has chosen something that the gamepad steps through. */
void pad_keys_typed(struct pad_keys *p, unsigned vk);

#endif
