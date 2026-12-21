/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <assert.h>
#include <string.h>

#include "pe32_user.h"

static pe32_u8 image[0x400];
static int notifies;
static struct pe32_cursor_desc last;

static void put16(unsigned off, unsigned v)
{
    image[off] = (pe32_u8)v;
    image[off + 1] = (pe32_u8)(v >> 8);
}

static void put32(unsigned off, unsigned v)
{
    put16(off, v & 0xffff);
    put16(off + 2, v >> 16);
}

static void on_cursor(const struct pe32_cursor_desc *cursor)
{
    notifies++;
    last = *cursor;
}

/* 8x8 monochrome cursor. The top row is black, white, clear, then inverted
 * (drawn white). Hotspot is (3, 4). Group cursor 2000 points at RT_CURSOR 1. */
static void build_cursor_image(void)
{
    unsigned y;
    memset(image, 0, sizeof image);
    put32(0x3c, 0x20);
    put32(0x20 + 0x78 + 16, 0x100);
    put32(0x20 + 0x7c + 16, 0x300);
    /* Root: type 12 (group cursor) and type 1 (cursor). */
    put16(0x100 + 14, 2);
    put32(0x110, 12);
    put32(0x114, 0x80000000u | 0x20);
    put32(0x118, 1);
    put32(0x11c, 0x80000000u | 0x40);
    /* Name dirs: id 2000 and id 1. */
    put16(0x120 + 14, 1);
    put32(0x130, 2000);
    put32(0x134, 0x80000000u | 0x60);
    put16(0x140 + 14, 1);
    put32(0x150, 1);
    put32(0x154, 0x80000000u | 0x80);
    /* Lang dirs -> data entries. */
    put16(0x160 + 14, 1);
    put32(0x170, 0x409);
    put32(0x174, 0xa0);
    put16(0x180 + 14, 1);
    put32(0x190, 0x409);
    put32(0x194, 0xb0);
    put32(0x1a0, 0x1c0);
    put32(0x1a4, 20);
    put32(0x1b0, 0x1e0);
    put32(0x1b4, 116);
    /* NEWHEADER + one CURSORDIRENTRY. The id is the last word of the entry. */
    put16(0x1c2, 2);
    put16(0x1c4, 1);
    put16(0x1c0 + 18, 1);
    /* Hotspot, then a 1-bit DIB of height 16 (XOR mask over AND mask). */
    put16(0x1e0, 3);
    put16(0x1e2, 4);
    put32(0x1e4, 40);
    put32(0x1e8, 8);
    put32(0x1ec, 16);
    put16(0x1f0, 1);
    put16(0x1f2, 1);
    image[0x20c + 4] = 255;
    image[0x20c + 5] = 255;
    image[0x20c + 6] = 255;
    for (y = 0; y < 8; y++) {
        memset(image + 0x234 + y * 4, 0xff, 4);
    }
    /* Top visual row is DIB row 7. XOR 0x50, AND 0x3F. */
    image[0x230] = 0x50;
    image[0x250] = 0x3f;
}

static void test_lock_keys(void)
{
    assert(pe32_user_get_key_state(0x14) == 0);
    pe32_user_input_event(PE32_INPUT_KEY, 0x14, 1);
    assert(pe32_user_get_key_state(0x14) == 0x8001);
    pe32_user_input_event(PE32_INPUT_KEY, 0x14, 1);
    assert(pe32_user_get_key_state(0x14) == 0x8001);
    pe32_user_input_event(PE32_INPUT_KEY, 0x14, 0);
    assert(pe32_user_get_key_state(0x14) == 1);
    pe32_user_input_event(PE32_INPUT_KEY, 0x14, 1);
    assert(pe32_user_get_key_state(0x14) == 0x8000);
    pe32_user_input_event(PE32_INPUT_KEY, 0x14, 0);
    assert(pe32_user_get_key_state(0x14) == 0);

    pe32_user_input_event(PE32_INPUT_KEY, 0x90, 1);
    pe32_user_input_event(PE32_INPUT_KEY, 0x90, 0);
    assert(pe32_user_get_key_state(0x90) == 1);
    pe32_user_input_event(PE32_INPUT_KEY, 0x91, 1);
    pe32_user_input_event(PE32_INPUT_KEY, 0x91, 0);
    assert(pe32_user_get_key_state(0x91) == 1);

    pe32_user_input_event(PE32_INPUT_KEY, 0x11, 1);
    assert(pe32_user_get_key_state(0x11) == 0x8000);
    pe32_user_input_event(PE32_INPUT_KEY, 0x11, 1);
    assert(pe32_user_get_key_state(0x11) == 0x8000);
    pe32_user_input_event(PE32_INPUT_KEY, 0x11, 0);
    assert(pe32_user_get_key_state(0x11) == 0);
}

static void test_cursors(void)
{
    struct pe32_module m;
    pe32_u32 arrow, hand, again;
    build_cursor_image();
    memset(&m, 0, sizeof m);
    m.image = image;
    m.size = sizeof image;
    m.base = 0x10000;
    m.path = "x.exe";
    pe32_win32_initialize(&m, 1);
    pe32_user_set_cursor_notify(on_cursor);

    arrow = pe32_user_load_cursor_a(0, 0x7f00);
    assert(arrow);
    assert(pe32_user_load_cursor_a(0, 0x7f00) == arrow);
    assert(pe32_user_set_cursor(arrow) == 0);
    assert(notifies == 1);
    assert(!last.hidden && last.system == 32512 && !last.argb);
    assert(pe32_user_set_cursor(arrow) == arrow);
    assert(notifies == 1);

    hand = pe32_user_load_cursor_a(m.base, 2000);
    assert(hand && hand != arrow);
    assert(pe32_user_set_cursor(hand) == arrow);
    assert(notifies == 2);
    assert(!last.hidden && !last.system);
    assert(last.width == 8 && last.height == 8);
    assert(last.hot_x == 3 && last.hot_y == 4);
    assert(last.argb);
    assert(last.argb[0] == 0xff000000u);
    assert(last.argb[1] == 0xffffffffu);
    assert(last.argb[2] == 0);
    assert(last.argb[3] == 0xffffffffu);
    assert(last.argb[8] == 0);

    again = pe32_user_load_cursor_a(m.base, 2000);
    assert(again && again != hand);
    assert(pe32_user_load_cursor_a(m.base, 1999) == 0);
    assert(pe32_user_set_cursor(0) == hand);
    assert(notifies == 3 && last.hidden);
    assert(pe32_user_set_cursor(0xdead) == 0);
    assert(notifies == 3);
    assert(pe32_user_set_cursor(again) == 0);
    assert(notifies == 4 && last.argb[0] == 0xff000000u);
}

int main(void)
{
    test_lock_keys();
    test_cursors();
    return 0;
}
