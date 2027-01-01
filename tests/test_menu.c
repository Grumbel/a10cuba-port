/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#undef NDEBUG
#include "menu.h"
#include "gamepad_map.h"
#include "pad_help.h"

#include <assert.h>
#include <string.h>

static struct settings settings;
static struct menu menu = {.settings = &settings, .flying = true, .can_plan = true,
                           .can_start = true, .has_opengl = true, .has_headset = true};
static uint32_t side[MENU_SIDE_WIDTH * MENU_HEIGHT * MENU_SCALE * MENU_SCALE];

static void keys(enum menu_key key, int count)
{
    while (count--) assert(menu_key(&menu, key) == MENU_NOTHING);
}

/* Help while LB or RB is held: on both sides, with the middle left free. */
static void test_pad_help(void)
{
    static uint32_t picture[2][MENU_WIDTH * MENU_HEIGHT * MENU_SCALE * MENU_SCALE];
    const size_t wide = MENU_WIDTH * MENU_SCALE, size = sizeof picture[0] / sizeof *picture[0];
    for (int layer = 1; layer < 4; ++layer) {
        menu_draw_notice(picture[0], NULL);
        pad_help_draw(picture[0], layer & 1, layer & 2, &pad_labels_xbox);
        int left = 0, right = 0;
        for (size_t i = 0; i < size; ++i) {
            size_t x = i % wide;
            if (!picture[0][i]) continue;
            assert(x < wide / 3 || x >= wide - wide / 3);
            ++*(x < wide / 2 ? &left : &right);
        }
        assert(left && right);
        assert(layer == 1 || memcmp(picture[0], picture[1], sizeof picture[0]));
        memcpy(picture[1], picture[0], sizeof picture[0]);
    }
    menu_draw_notice(picture[0], NULL);
    pad_help_draw(picture[0], true, true, &pad_labels_sony);
    assert(memcmp(picture[0], picture[1], sizeof picture[0]));
}

int main(void)
{
    test_pad_help();
    /* The page about the gamepad knows everything it can do. */
    for (int button = 0; button < GP_BUTTON_COUNT; ++button)
        for (int layer = 0; layer < 4; ++layer)
            assert(!gamepad_action(button, layer & 1, layer >> 1) ||
                   *menu_action_of(button, layer & 1, layer >> 1));
    settings_load(&settings, NULL);
    /* The new renderer with the cockpit in 3D. */
    assert(settings.now[SET_POLYGONS] == 2 && settings.now[SET_COCKPIT] == 1);
    assert(settings.now[SET_SHADOWS] == 1);
    menu_open(&menu);
    menu_draw(&menu);
    assert(menu.pixels[sizeof menu.pixels / sizeof *menu.pixels / 2 +
                       MENU_WIDTH * MENU_SCALE / 2] >> 24);
    unsigned revision = menu.revision;
    menu_draw(&menu);
    assert(menu.revision == revision);  /* nothing to upload again */
    assert(!menu.pixels[0]);        /* the game shows around it */

    /* Continue closes it. The list wraps to Quit, which ends the flight only
     * when selected twice in a row. */
    keys(MENU_SELECT, 1);
    assert(!menu.depth);
    menu_open(&menu);
    keys(MENU_UP, 1);
    keys(MENU_SELECT, 1);
    assert(menu.message[0]);
    keys(MENU_UP, 1);
    keys(MENU_DOWN, 1);
    keys(MENU_SELECT, 1);
    assert(menu_key(&menu, MENU_SELECT) == MENU_QUIT);

    /* Graphics: the first entry is on or off, whatever the direction. */
    menu_open(&menu);
    keys(MENU_DOWN, 1);
    keys(MENU_SELECT, 1);
    assert(menu_key(&menu, MENU_LEFT) == MENU_CHANGED && menu.setting == SET_FULLSCREEN);
    assert(settings.now[SET_FULLSCREEN] == 1);
    assert(menu_key(&menu, MENU_SELECT) == MENU_CHANGED && settings.now[SET_FULLSCREEN] == 0);
    menu_draw(&menu);
    keys(MENU_BACK, 2);
    assert(!menu.depth);

    /* The headset only reports the wish. The owner of the menu switches. */
    menu_open(&menu);
    keys(MENU_DOWN, 4);
    keys(MENU_SELECT, 1);
    assert(menu_key(&menu, MENU_RIGHT) == MENU_HEADSET && menu.wanted == HEADSET_ON);
    assert(menu_key(&menu, MENU_LEFT) == MENU_HEADSET && menu.wanted == HEADSET_AUTO);
    menu.headset = HEADSET_AUTO;
    menu_draw(&menu);
    keys(MENU_UP, 1);
    assert(menu_key(&menu, MENU_SELECT) == MENU_RECENTER);
    menu.headset = HEADSET_OFF;     /* the session ended: a shorter page */
    menu_draw(&menu);
    assert(menu_key(&menu, MENU_RIGHT) == MENU_HEADSET);

    /* The mouse finds entries by their place. */
    menu_open(&menu);
    int found = 0;
    for (int y = 0; y < MENU_HEIGHT; ++y) found += menu_point(&menu, MENU_WIDTH / 2, y);
    assert(found == 9 * 22);
    assert(menu.stack[0].at == 8);
    assert(!menu_point(&menu, 2, MENU_HEIGHT / 2));

    /* Saved states: what is lost has to be confirmed. */
    static struct saved_state states[MENU_STATES];
    menu.can_save = menu.can_load = true;
    menu_open(&menu);
    keys(MENU_DOWN, 2);
    keys(MENU_SELECT, 1);
    menu_draw(&menu);
    keys(MENU_SELECT, 1);           /* the empty list */
    keys(MENU_DELETE, 2);
    assert(menu.depth == 2);
    for (int i = 0; i < MENU_STATES; ++i) {
        states[i] = (struct saved_state){.process = 100 + i, .when = "2026-12-30 21:14",
                                         .quick = i == 1, .width = STATE_WIDTH, .height = 2};
        menu.states[menu.state_count++] = &states[i];
    }
    keys(MENU_UP, 1);
    menu_draw(&menu);               /* scrolls to the last */
    assert(menu.stack[1].top == MENU_STATES - 10);
    assert(menu_key(&menu, MENU_SELECT) == MENU_LOAD && menu.process == 100 + MENU_STATES - 1);
    assert(!menu.depth);
    menu_open(&menu);
    keys(MENU_DOWN, 1);
    keys(MENU_SELECT, 1);
    keys(MENU_SELECT, 1);           /* a new one, but the list is full */
    assert(menu.message[0]);
    keys(MENU_DOWN, 2);
    keys(MENU_SELECT, 1);
    keys(MENU_DELETE, 1);           /* another question */
    assert(menu_key(&menu, MENU_DELETE) == MENU_REMOVE && menu.process == 102 && menu.depth == 2);
    keys(MENU_SELECT, 1);
    assert(menu_key(&menu, MENU_SELECT) == MENU_SAVE && menu.process == 102);
    menu.state_count = 0;
    menu.can_save = menu.can_load = false;

    /* Text pages scroll and close. */
    menu_open(&menu);
    keys(MENU_DOWN, 3);
    keys(MENU_SELECT, 2);
    keys(MENU_DOWN, 50);
    menu_draw(&menu);
    keys(MENU_BACK, 3);
    menu_draw_side(0, side);
    menu_draw_side(1, side);
    return 0;
}
