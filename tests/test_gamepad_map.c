/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#undef NDEBUG
#include "pad_keys.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static char out[2048];       /* "+4d " for a key that goes down, "-4d " up */
static int rudder, maps;
static char said[64];

static void key(unsigned vk, bool down)
{
    size_t n = strlen(out);
    snprintf(out + n, sizeof out - n, "%c%02x ", down ? '+' : '-', vk);
}
static void set_rudder(int value) { rudder = value; }
static void open_map(void) { ++maps; }
static void notice(const char *text) { snprintf(said, sizeof said, "%s", text); }

static struct pad_keys pad = {.now = 1000, .key = key, .rudder = set_rudder, .open_map = open_map,
                              .notice = notice, .empty = {[1] = true, [10] = true}};

/* What was sent since the last time. */
static void expect(const char *keys)
{
    if (strcmp(out, keys)) fprintf(stderr, "expected '%s', got '%s'\n", keys, out);
    assert(!strcmp(out, keys));
    out[0] = 0;
}

static void later(unsigned ms)
{
    for (; ms; --ms) pad_keys_tick(&pad, pad.now + 1);
}
/* After all of them had their time. */
static void expect_soon(const char *keys) { later(600); expect(keys); }
static void down(int button) { pad_keys_press(&pad, button, true); }
static void up(int button) { pad_keys_press(&pad, button, false); }
static void tap(int button) { down(button); up(button); }

static void test_table(void)
{
    int layer, button;
    assert(gamepad_axis_value(-32768) == 0);
    assert(gamepad_axis_value(0) == 32767);
    assert(gamepad_axis_value(32767) == 65534);
    for (int percent = 20; percent <= 100; percent += 20) {
        assert(gamepad_stick_curve(0, percent) == 0);
        assert(gamepad_stick_curve(32767, percent) == 32767);
        assert(gamepad_stick_curve(-32768, percent) == -32767);
        for (int value = 1; value <= 32767; ++value) {
            int now = gamepad_stick_curve(value, percent);
            assert(now >= gamepad_stick_curve(value - 1, percent));
            assert(now == -gamepad_stick_curve(-value, percent));
            assert(percent == 100 ? now == value : now <= gamepad_stick_curve(value, percent + 20));
        }
    }
    assert(gamepad_stick_curve(1000, 40) == 400);
    for (layer = 0; layer < 4; layer++) {
        int lb = layer & 1, rb = layer >> 1;
        /* Start opens the menu of the port; LB and RB never do anything alone. */
        assert(!gamepad_action(GP_START, lb, rb));
        assert(!gamepad_action(GP_LB, lb, rb) && !gamepad_action(GP_RB, lb, rb));
        /* No two buttons in one layer do the same. */
        for (button = 0; button < GP_BUTTON_COUNT; button++) {
            unsigned action = gamepad_action(button, lb, rb);
            for (int other = button + 1; action && other < GP_BUTTON_COUNT; other++)
                assert(gamepad_action(other, lb, rb) != action);
            /* What cannot be undone needs both. */
            if (layer < 3) assert(action != (GP_ALT | 'E') && action != (GP_ALT | 'J'));
        }
    }
    assert(!gamepad_action(GP_BUTTON_COUNT, 0, 0) && !gamepad_action(-1, 0, 0));
}

static void test_buttons(void)
{
    later(1000);
    /* At once, but the game sees one event in each of its steps. */
    tap(GP_A); expect("+0d ");
    later(49); expect("");
    later(1); expect("-0d ");
    later(100);
    /* The cannon fires until RT is up, whatever happens with RB. */
    down(GP_RT); down(GP_RB); later(100); expect("+60 "); up(GP_RT); expect("-60 ");
    tap(GP_B); expect_soon("+ba -ba ");
    up(GP_RB); expect_soon("");
    tap(GP_BACK); expect_soon(""); assert(maps == 1);
    /* A trigger without a use in its layer does not become the brakes. */
    down(GP_LB); down(GP_RB); down(GP_LT); up(GP_LB); up(GP_RB); down(GP_LT); up(GP_LT);
    expect_soon("");
}

static void test_modifiers(void)
{
    /* Alt is down around the key, also for a short press; what comes next waits. */
    down(GP_LB); down(GP_RB); tap(GP_BACK); up(GP_LB); up(GP_RB); tap(GP_Y);
    expect("+12 ");
    later(49); expect("");
    later(1); expect("+45 ");
    later(50); expect("-45 ");
    later(50); expect("-12 ");
    expect_soon("+4d -4d ");
    /* Trim repeats while held, and stops. */
    down(GP_LB); down(GP_DLEFT); later(390); expect("+10 +db -db -10 ");
    later(160); expect("+10 +db -db -10 ");
    up(GP_DLEFT); expect_soon("+10 +db -db -10 "); expect_soon("");     /* had begun */
    down(GP_DUP); later(451); expect("+db -db +db ");
    up(GP_DUP); up(GP_LB); expect_soon("-db ");
    /* The zoom goes on until the trigger is let go. */
    down(GP_RB); down(GP_RT); expect_soon("+10 +26 -10 "); later(2000); expect("");
    up(GP_RB); up(GP_RT); expect_soon("-26 ");
    down(GP_RB); tap(GP_LT); up(GP_RB); expect_soon("+10 +28 -10 -28 ");
}

static void test_stick(void)
{
    pad_keys_stick(&pad, 12000, -20000); expect_soon("+bb "); assert(rudder == 12000);
    /* LB or RB do not change what it does until it was in the centre. */
    down(GP_RB); pad_keys_stick(&pad, 12000, -21000); expect_soon(""); assert(rudder == 12000);
    pad_keys_stick(&pad, 0, 0); expect_soon("-bb "); assert(!rudder);
    pad_keys_stick(&pad, 20000, 20000); expect_soon("+28 +27 "); assert(!rudder);
    up(GP_RB); pad_keys_stick(&pad, 20000, 13000); expect_soon(""); assert(!rudder);
    pad_keys_stick(&pad, 0, 0); expect_soon("-28 -27 ");
    /* One HUD mode, not the brightness as well. */
    down(GP_LB); pad_keys_stick(&pad, 30000, 20000); expect_soon("+30 ");
    pad_keys_stick(&pad, 0, 0); up(GP_LB); expect_soon("-30 ");
}

static void test_steps(void)
{
    /* Hold one, tap the other. */
    down(GP_RB); tap(GP_LB); expect_soon("+32 -32 "); tap(GP_LB); expect_soon("+33 -33 ");
    down(GP_LB); tap(GP_B); up(GP_LB); up(GP_RB); expect_soon("+42 -42 ");
    /* Holding both to read the help is no tap. */
    down(GP_LB); down(GP_RB); later(400); up(GP_RB); up(GP_LB); expect_soon("");
    pad_keys_typed(&pad, '7');
    down(GP_LB); tap(GP_RB); up(GP_LB); expect_soon("+31 -31 ");
    /* Stations without weapons are left out, around the end as well. */
    down(GP_RB);
    tap(GP_DRIGHT); expect_soon("+7b -7b +70 -70 "); assert(!strcmp(said, "Station 1"));
    tap(GP_DRIGHT); expect_soon("+7b -7b +72 -72 ");
    tap(GP_DLEFT); tap(GP_DLEFT); expect_soon("+7b -7b +70 -70 +7b -7b +79 -79 ");
    pad_keys_typed(&pad, 0x74);
    tap(GP_DRIGHT); expect_soon("+7b -7b +75 -75 ");
    tap(GP_RSTICK); expect_soon("+52 -52 +52 -52 ");
    tap(GP_Y); expect_soon("+52 -52 +4d -4d +53 -53 "); assert(!strcmp(said, "Release: single"));
    tap(GP_Y); tap(GP_Y); later(2000); out[0] = 0;
    tap(GP_Y); expect_soon("+52 -52 +4d -4d +52 -52 +50 -50 ");
    up(GP_RB); expect_soon("");
}

static void test_release(void)
{
    /* The menu opens: nothing stays down, also if the game misses it at first. */
    down(GP_RT); pad_keys_stick(&pad, 0, 32767); down(GP_LB); down(GP_BACK);
    later(150); expect("+60 +bd +12 +49 ");
    pad_keys_release(&pad); expect("-60 -bd -49 -12 ");
    expect_soon("-60 -bd -49 -12 ");
    tap(GP_A); expect_soon("+0d -0d ");
    /* More than it can keep. */
    for (int i = 0; i < 100; ++i) tap(GP_A);
    later(5000);
    assert(!strcmp(out + strlen(out) - 8, "+0d -0d "));
}

int main(void)
{
    test_table();
    test_buttons();
    test_modifiers();
    test_stick();
    test_steps();
    test_release();
    return 0;
}
