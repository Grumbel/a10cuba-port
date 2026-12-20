/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include <assert.h>

#include "pe32_sys.h"
#include "pe32_user.h"
#include "pe32_winmm.h"

static pe32_u32 fake_clock(void) { return 1234; }

static void connect_gamepad(void)
{
    pe32_user_input_event(PE32_WINMM_PRESENT, 1, 0);
    pe32_user_input_event(PE32_WINMM_AXIS, 0, 65535);
    pe32_user_input_event(PE32_WINMM_AXIS, 1, 15000);
    pe32_user_input_event(PE32_WINMM_AXIS, 3, 100);
}

static void test_mission_start(void)
{
    pe32_u32 key, type, size = 4, device = 0, id = 1;
    pe32_u32 info[4], ex[13] = {52, 0xcff}, caps[101];

    /* The game caches preferences before the pad connects. */
    pe32_sys_prefer_joystick();
    assert(pe32_win32_reg_open_key_ex_a(0x80000001u,
        "Software\\Parsoft\\A-10 Cuba\\Preferences\\Devices", 0, 1, &key) == 0);
    assert(pe32_win32_reg_query_value_ex_a(key, "Device", 0, &type,
                                           (pe32_u8 *)&device, &size) == 0);
    assert(type == 4 && size == 4 && device == 3);
    assert(pe32_win32_reg_query_value_ex_a(key, "Joystick", 0, &type,
                                           (pe32_u8 *)&id, &size) == 0);
    assert(type == 4 && size == 4 && id == 0);

    /* The EXE tries both position calls before falling back to mouse. */
    assert(pe32_win32_joy_get_dev_caps_a(id, caps, sizeof caps) == 0);
    assert(pe32_win32_joy_get_pos_ex(id, ex) == 167);
    assert(pe32_win32_joy_get_pos(id, info) == 167);

    pe32_winmm_set_joystick_sync(connect_gamepad);
    assert(pe32_win32_joy_get_dev_caps_a(id, caps, sizeof caps) == 0);
    assert(caps[10] == 65535 && caps[12] == 65535 && caps[19] == 65535);
    assert(caps[24] == 2 && caps[26] == 3); /* R, no throttle */
    assert(caps[15] > 3); /* selects joyGetPosEx, which includes R */
    assert(pe32_win32_joy_get_pos_ex(id, ex) == 0);
    assert(ex[2] == 65535 && ex[3] == 15000 && ex[5] == 100);
    pe32_winmm_set_joystick_sync(0);
    pe32_user_input_event(PE32_WINMM_PRESENT, 0, 0);
}

int main(void)
{
    pe32_u32 address = 1;
    assert(pe32_win32_time_get_time() == 0);
    pe32_winmm_set_clock(fake_clock);
    assert(pe32_win32_time_get_time() == 1234);
    assert(pe32_win32_joy_get_pos(0, 0) == 167);
    assert(pe32_win32_joy_get_pos_ex(0, 0) == 167);
    assert(pe32_win32_joy_get_dev_caps_a(0, 0, 0) == 165);
    assert(pe32_win32_joy_get_num_devs() == 1);
    test_mission_start();
    {
        pe32_u32 info[4], ex[13] = {52}, caps[101] = {0};
        assert(pe32_win32_joy_get_pos(0, info) == 167);
        pe32_winmm_input_event(PE32_WINMM_PRESENT, 1, 0);
        pe32_winmm_input_event(PE32_WINMM_AXIS, 0, 65535);
        pe32_winmm_input_event(PE32_WINMM_AXIS, 3, 100);
        pe32_winmm_input_event(PE32_WINMM_BUTTON, 2, 1);
        assert(pe32_win32_joy_get_pos(0, info) == 0);
        assert(info[0] == 65535 && info[1] == 32767 && info[3] == 4);
        assert(pe32_win32_joy_get_pos(1, info) == 167);
        assert(pe32_win32_joy_get_pos_ex(0, ex) == 0);
        assert(ex[2] == 65535 && ex[5] == 100 && ex[8] == 4 && ex[9] == 1);
        assert(pe32_win32_joy_get_dev_caps_a(0, caps, 404) == 0);
        assert(caps[10] == 65535 && caps[15] == 32 && caps[27] == 32);
        pe32_winmm_input_event(PE32_WINMM_PRESENT, 0, 0);
        assert(pe32_win32_joy_get_pos(0, info) == 167);
    }
    assert(pe32_win32_play_sound_a(0, 0, 0));
    assert(pe32_winmm_resolve("mciSendCommandA", &address) == PE32_LINK_MISSING);
    return 0;
}
