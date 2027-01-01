/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "pad_keys.h"

#include <stdio.h>
#include <stdlib.h>

enum {
    SHIFT_KEY = 0x10, ALT_KEY = 0x12,
    APART = 50,                         /* milliseconds, more than a step takes */
    DELAY = 400, REPEAT = 100, TAP = 300,
    NOTHING = GP_ACTION | 0xfff,        /* held, but the layer has no use for it */
    CENTRE = 8000, PRESSED = 16000, LET_GO = 12000, VIEWS = 7
};

static void next_step(struct pad_keys *p)
{
    unsigned vk = p->steps[p->first].vk;
    bool down = p->steps[p->first].down;
    p->first = (p->first + 1) % PAD_STEPS;
    --p->count;
    p->last = p->now;
    p->key(vk, down);
}

static void run_steps(struct pad_keys *p)
{
    while (p->count && p->now - p->last >= APART) next_step(p);
}

static void step(struct pad_keys *p, unsigned vk, bool down)
{
    if (p->count == PAD_STEPS) next_step(p);
    int at = (p->first + p->count++) % PAD_STEPS;
    p->steps[at].vk = vk;
    p->steps[at].down = down;
    run_steps(p);
}

static void type(struct pad_keys *p, unsigned vk)
{
    step(p, vk, true);
    step(p, vk, false);
}

static void type_with(struct pad_keys *p, unsigned modifier, unsigned vk)
{
    step(p, modifier, true);
    type(p, vk);
    step(p, modifier, false);
}

/* The game looks at the modifier only when the key goes down. */
static void hold_with(struct pad_keys *p, unsigned modifier, unsigned vk)
{
    step(p, modifier, true);
    step(p, vk, true);
    step(p, modifier, false);
}

static void next_view(struct pad_keys *p)
{
    p->view = (p->view ? p->view : 1) % VIEWS + 1;
    type(p, '0' + (unsigned)p->view);
}

/* The game's keys switch single stations on and off. */
static void next_station(struct pad_keys *p, int direction)
{
    char text[32];
    int at = p->station ? p->station - 1 : direction > 0 ? PAD_STATIONS - 1 : 0;
    for (int i = 0; i < PAD_STATIONS; ++i) {
        at = (at + direction + PAD_STATIONS) % PAD_STATIONS;
        if (p->empty[at]) continue;
        p->station = at + 1;
        type(p, 0x7b);
        type(p, 0x70 + (unsigned)at);
        snprintf(text, sizeof text, "Station %d", p->station);
        p->notice(text);
        return;
    }
    p->notice("No weapons");
}

/* Without the jettison mode, which drops weapons unarmed. */
static void next_release(struct pad_keys *p)
{
    static const struct { const char *keys, *text; } modes[] = {
        {"RMS", "Release: single"}, {"RMP", "Release: pairs"},
        {"RMRS", "Release: ripple single"}, {"RMRP", "Release: ripple pairs"},
    };
    int mode = p->release;
    p->release = (mode + 1) % (int)(sizeof modes / sizeof *modes);
    for (const char *c = modes[mode].keys; *c; ++c) type(p, (unsigned char)*c);
    p->notice(modes[mode].text);
}

static void begin(struct pad_keys *p, unsigned action)
{
    unsigned vk = action & 0xff;
    switch (action) {
    case NOTHING: return;
    case GP_LIVE_MAP: p->open_map(); return;
    case GP_NEXT_VIEW: next_view(p); return;
    case GP_REAR_VIEW: type(p, 'R'); type(p, 'R'); return;
    case GP_LAST_STATION: next_station(p, -1); return;
    case GP_NEXT_STATION: next_station(p, 1); return;
    case GP_NEXT_RELEASE: next_release(p); return;
    default: break;
    }
    if (action & (GP_SHIFT | GP_ALT)) {
        (action & GP_HOLD ? hold_with : type_with)(p, action & GP_ALT ? ALT_KEY : SHIFT_KEY, vk);
        return;
    }
    pad_keys_typed(p, vk);
    step(p, vk, true);
}

static bool is_held_key(unsigned action)
{
    return action && !(action & GP_ACTION) && (action & GP_HOLD || !(action & (GP_SHIFT | GP_ALT)));
}

static void press(struct pad_keys *p, int button, bool down, bool lb, bool rb)
{
    unsigned action = p->held[button];
    if (down) {
        p->other = true;
        if (action) return;
        action = gamepad_action(button, lb, rb);
        if (!action) action = NOTHING;
        p->held[button] = action;
        p->again[button] = p->now + DELAY;
        begin(p, action);
    } else {
        p->held[button] = 0;
        if (is_held_key(action)) step(p, action & 0xff, false);
    }
}

void pad_keys_press(struct pad_keys *p, int button, bool down)
{
    if (button == GP_LB || button == GP_RB) {
        bool *held = button == GP_LB ? &p->lb : &p->rb;
        bool both = p->lb && p->rb;
        if (*held == down) return;
        *held = down;
        if (p->lb && p->rb) {
            p->other = false;
            p->both = p->now;
        } else if (both && !p->other && p->now - p->both < TAP) {
            next_view(p);       /* a tap on one while the other is held */
        }
        return;
    }
    press(p, button, down, p->lb, p->rb);
}

static void direction(struct pad_keys *p, int button, int value)
{
    bool held = p->held[button] != 0;
    if (value > PRESSED && !held) press(p, button, true, p->stick_lb, p->stick_rb);
    else if (value < LET_GO && held) press(p, button, false, false, false);
}

void pad_keys_stick(struct pad_keys *p, int x, int y)
{
    p->stick_x = x;
    p->stick_y = y;
    /* LB and RB count when it leaves the centre. Afterwards they do not turn
     * throttle and rudder into something else, or the other way around. */
    bool out = abs(x) > CENTRE || abs(y) > CENTRE;
    if (!out || !p->stick_out) {
        p->stick_lb = p->lb;
        p->stick_rb = p->rb;
    }
    p->stick_out = out;
    bool flying = !p->stick_lb && !p->stick_rb;
    p->rudder(flying ? x : 0);
    /* One direction at a time, except for looking around. */
    if (p->stick_lb && !p->stick_rb) {
        if (abs(x) > abs(y)) y = 0;
        else x = 0;
    }
    direction(p, GP_SUP, -y);
    direction(p, GP_SDOWN, y);
    direction(p, GP_SLEFT, -x);
    direction(p, GP_SRIGHT, x);
}

void pad_keys_tick(struct pad_keys *p, unsigned long long now)
{
    p->now = now;
    run_steps(p);
    for (int button = 0; button < GP_BUTTON_COUNT; ++button) {
        unsigned action = p->held[button], vk = action & 0xff;
        if (!(action & GP_REPEAT) || p->count || now < p->again[button]) continue;
        p->again[button] = now + REPEAT;
        if (is_held_key(action)) step(p, vk, false);
        begin(p, action);
    }
}

void pad_keys_release(struct pad_keys *p)
{
    unsigned up[GP_BUTTON_COUNT + PAD_STEPS];
    int n = 0;
    for (int button = 0; button < GP_BUTTON_COUNT; ++button) {
        if (is_held_key(p->held[button])) up[n++] = p->held[button] & 0xff;
        p->held[button] = 0;
    }
    for (; p->count; p->first = (p->first + 1) % PAD_STEPS, --p->count)
        if (!p->steps[p->first].down) up[n++] = p->steps[p->first].vk;
    for (int i = 0; i < n; ++i) p->key(up[i], false);
    p->last = p->now;
    for (int i = 0; i < n && i < PAD_STEPS; ++i) step(p, up[i], false);
    p->lb = p->rb = p->stick_out = false;
    pad_keys_stick(p, 0, 0);
}

void pad_keys_typed(struct pad_keys *p, unsigned vk)
{
    if (vk >= '1' && vk < '1' + VIEWS) p->view = (int)(vk - '0');
    if (vk >= 0x70 && vk < 0x70 + PAD_STATIONS) p->station = (int)(vk - 0x70) + 1;
}
