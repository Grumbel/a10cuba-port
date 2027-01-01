/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_MENU_H
#define A10_MENU_H

#include "settings.h"

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

/* The port's own menu, over the picture of the game: pages, keys and drawing.
 * app.c shows it and carries out the actions. No SDL here. */

enum { MENU_WIDTH = 480, MENU_HEIGHT = 360, MENU_SIDE_WIDTH = 240, MENU_DEPTH = 4,
       MENU_SCALE = 3 /* pixels of the picture for each of these units */ };

enum headset { HEADSET_OFF, HEADSET_ON, HEADSET_AUTO };

enum menu_key { MENU_UP, MENU_DOWN, MENU_LEFT, MENU_RIGHT, MENU_SELECT, MENU_BACK, MENU_DELETE };

/* A saved state of the mission, see docs/savestates.md. */
enum { MENU_STATES = 32, STATE_WIDTH = 160 * MENU_SCALE, STATE_HEIGHT = 120 * MENU_SCALE };
struct saved_state {
    int process;            /* the waiting copy of the game */
    int mission;
    bool quick;             /* of the shortcut; only one */
    char when[24], where[48];
    int width, height;      /* of the picture, or 0 */
    uint32_t picture[STATE_WIDTH * STATE_HEIGHT];   /* RGBA bytes, no gaps */
};

enum menu_action {
    MENU_NOTHING,
    MENU_CHANGED,           /* menu->setting */
    MENU_HEADSET,           /* menu->wanted */
    MENU_RECENTER,
    MENU_MAP,               /* of the running mission */
    MENU_SAVE, MENU_LOAD,   /* menu->process */
    MENU_COCKPIT,           /* from another unit back to the player's own */
    MENU_REMOVE,            /* the state menu->process */
    MENU_RESTART, MENU_PLAN, MENU_START, MENU_QUIT
};

enum menu_page {
    PAGE_MAIN, PAGE_GRAPHICS, PAGE_SOUND, PAGE_CONTROLS, PAGE_KEYBOARD, PAGE_GAMEPAD,
    PAGE_HEADSET, PAGE_SAVE, PAGE_LOAD
};

struct menu {
    /* What there is to offer; set before menu_open and kept current. */
    struct settings *settings;
    bool flying, can_plan, can_start;
    bool can_save, can_load;
    struct saved_state *states[MENU_STATES];    /* newest first */
    int state_count;
    bool can_map, viewing;  /* the live map works; the player looks at another unit */
    bool has_opengl, has_headset;
    enum headset headset;
    char gamepad[48];

    /* Filled in for the action. */
    enum setting setting;
    enum headset wanted;
    int process;            /* of a saved state, 0 for a new one */

    struct {
        enum menu_page page;
        int at, top;        /* selected and first visible entry */
    } stack[MENU_DEPTH];
    int depth;              /* 0 while the menu is closed */
    int confirm;            /* action to select again, or 0 */
    char message[96];
    unsigned revision;      /* counts the changes of the picture, from 1 */
    unsigned long long drawn;
    /* RGBA bytes, premultiplied */
    uint32_t pixels[MENU_WIDTH * MENU_HEIGHT * MENU_SCALE * MENU_SCALE];
};

void menu_open(struct menu *m);
enum menu_action menu_key(struct menu *m, enum menu_key key);
/* Mouse in the menu's 480x360 units. Returns true on an entry. */
bool menu_point(struct menu *m, int x, int y);
void menu_draw(struct menu *m);
/* A line of text, or null, at the bottom of an empty picture of the menu's size. */
void menu_draw_notice(uint32_t pixels[MENU_WIDTH * MENU_HEIGHT * MENU_SCALE * MENU_SCALE],
                      const char *text);
/* What a button of the gamepad does with LB and RB (gamepad_map.h), or "". */
const char *menu_action_of(int button, int lb, int rb);
/* The controls beside the menu: 0 keyboard, 1 gamepad. */
void menu_draw_side(int side, uint32_t pixels[MENU_SIDE_WIDTH * MENU_HEIGHT *
                                                MENU_SCALE * MENU_SCALE]);

#endif
