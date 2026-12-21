/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PE32_USER_H
#define A10_PE32_USER_H

#include "pe32_win32.h"

/* Headless USER32 subset: just enough state (hooks, window messages,
 * metrics, system colors) for the statically linked MFC startup. */
pe32_u32 PE32_WINAPI pe32_user_set_windows_hook_ex(pe32_u32 type, pe32_u32 proc,
                                                   pe32_u32 module,
                                                   pe32_u32 thread);
pe32_u32 PE32_WINAPI pe32_user_unhook_windows_hook_ex(pe32_u32 hook);
pe32_u32 PE32_WINAPI pe32_user_call_next_hook_ex(pe32_u32 hook, pe32_u32 code,
                                                 pe32_u32 wparam,
                                                 pe32_u32 lparam);
pe32_u32 PE32_WINAPI pe32_user_register_window_message_a(const char *name);
pe32_u32 PE32_WINAPI pe32_user_get_system_metrics(pe32_u32 index);
pe32_u32 PE32_WINAPI pe32_user_get_sys_color(pe32_u32 index);
pe32_u32 PE32_WINAPI pe32_user_get_cursor_pos(pe32_u32 *point);
enum { PE32_INPUT_KEY = 1, PE32_INPUT_MOVE = 2, PE32_INPUT_BUTTON = 3 };
typedef void (*pe32_user_input_poll_fn)(void);
void pe32_user_set_input_poll(pe32_user_input_poll_fn poll);
void pe32_user_poll_input(void);
void pe32_user_input_event(pe32_u32 type, pe32_u32 a, pe32_u32 b);
pe32_u32 PE32_WINAPI pe32_user_set_cursor_pos(pe32_u32 x, pe32_u32 y);
pe32_u32 PE32_WINAPI pe32_user_get_key_state(pe32_u32 vk);
/* Cursor the game last passed to SetCursor. hidden is set for a null
 * cursor. system is an IDC_* id when the cursor is a stock one; otherwise
 * argb holds width*height pixels (0xAARRGGBB, 0 alpha = transparent). */
struct pe32_cursor_desc {
    int hidden;
    int system;
    int width, height, hot_x, hot_y;
    const pe32_u32 *argb;
};
typedef void (*pe32_cursor_notify_fn)(const struct pe32_cursor_desc *cursor);
void pe32_user_set_cursor_notify(pe32_cursor_notify_fn notify);
pe32_u32 PE32_WINAPI pe32_user_load_cursor_a(pe32_u32 module, pe32_u32 name);
pe32_u32 PE32_WINAPI pe32_user_set_cursor(pe32_u32 cursor);
pe32_u32 PE32_WINAPI pe32_user_get_dc(pe32_u32 window);
pe32_u32 PE32_WINAPI pe32_user_release_dc(pe32_u32 window, pe32_u32 dc);
pe32_u32 PE32_WINAPI pe32_user_load_handle(pe32_u32 module, pe32_u32 name);
pe32_u32 PE32_WINAPI pe32_user_load_string_a(pe32_u32 module, pe32_u32 id,
                                             char *buffer, pe32_u32 max);
pe32_u32 PE32_WINAPI pe32_user_set_message_queue(pe32_u32 size);
int pe32_user_wsprintf_a(char *out, const char *fmt, ...);
pe32_u32 PE32_WINAPI pe32_user_wvsprintf_a(char *out, const char *fmt,
                                           const pe32_u32 *args);

/* Hook procedure registered for a type, or 0 (used by window creation). */
pe32_u32 pe32_user_hook_proc(pe32_u32 type);

enum pe32_link_status pe32_user_resolve(const char *name, pe32_u32 *address);

#endif
