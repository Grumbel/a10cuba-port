/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "status_notice.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const OFF_ON[] = {"off", "on"}, *const LOW_HIGH[] = {"low", "high"},
                  *const UP_DOWN[] = {"up", "down"}, *const FLAPS[] = {"up", "1/3", "2/3", "full"},
                  *const HUD[] = {"off", "NAV", "CCIP", "PAVE"},
                  *const RELEASE[] = {"jettison", "single", "pairs", "ripple single", "ripple pairs"},
                  *const ALTITUDE[] = {"barometric", "radar"}, *const MFD[] = {"off", "TV", "damage"};

#define NAMES(list) list, sizeof list / sizeof *list
static const struct { const char *what, *const *names; size_t count; } SETTINGS[STATUS_WORDS] = {
    [STATUS_GUN_HIGH] = {"Gun rate", NAMES(LOW_HIGH)},
    [STATUS_MASTER_ARM] = {"Master arm", NAMES(OFF_ON)},
    [STATUS_AUTOPILOT] = {"Autopilot", NAMES(OFF_ON)},
    [STATUS_TACAN] = {"TACAN", NAMES(OFF_ON)},
    [STATUS_SAS] = {"SAS", NAMES(OFF_ON)},
    [STATUS_ECM] = {"ECM", NAMES(OFF_ON)},
    [STATUS_GEAR_DOWN] = {"Gear", NAMES(UP_DOWN)},
    [STATUS_FLAPS] = {"Flaps", NAMES(FLAPS)},
    [STATUS_HUD_MODE] = {"HUD", NAMES(HUD)},
    [STATUS_RELEASE] = {"Release", NAMES(RELEASE)},
    [STATUS_RADAR_ALTITUDE] = {"Altimeter", NAMES(ALTITUDE)},
    [STATUS_MFD] = {"MFD", NAMES(MFD)},
};

/* Several things can change at once. */
static void add(char *text, size_t size, const char *more)
{
    size_t n = strlen(text);
    snprintf(text + n, size - n, "%s%s", n ? ", " : "", more);
}

static void trim(char *out, size_t size, const char *what, int value, const char *more, const char *less)
{
    if (!value) snprintf(out, size, "%s: centered", what);
    else snprintf(out, size, "%s: %d %s%s", what, abs(value), value > 0 ? more : less,
                  abs(value) >= TRIM_LIMIT ? " (limit)" : "");
}

static void describe(int i, const int32_t *now, char *out, size_t size)
{
    int value = now[i];
    *out = 0;
    switch (i) {
    case STATUS_TRIM_PITCH: trim(out, size, "Trim", value, "up", "down"); break;
    case STATUS_TRIM_RUDDER: trim(out, size, "Rudder trim", value, "left", "right"); break;
    case STATUS_CHAFF:
    case STATUS_FLARES: {
        const char *what = i == STATUS_CHAFF ? "Chaff" : "Flares";
        if (value > 0) snprintf(out, size, "%s: %d left", what, value);
        else snprintf(out, size, "%s: none left", what);
        break;
    }
    case STATUS_RIPPLE: snprintf(out, size, "Ripple count: %d", value); break;
    case STATUS_INTERVAL: snprintf(out, size, "Ripple interval: %d", value); break;
    default:
        if (value >= 0 && (size_t)value < SETTINGS[i].count)
            snprintf(out, size, "%s: %s", SETTINGS[i].what, SETTINGS[i].names[value]);
    }
}

bool status_notice_take(struct status_notice *s, uint32_t aircraft, const int32_t words[STATUS_WORDS],
                        uint64_t time, char *text, size_t size)
{
    enum { TOGETHER = 500 };
    bool fresh[STATUS_WORDS], silent = !s->known || s->aircraft != aircraft, any = false;
    for (int i = 0; i < STATUS_WORDS; ++i) {
        bool changed = !silent && s->now[i] != words[i];
        if (silent) s->fresh[i] = 0;
        if (changed) s->fresh[i] = time + TOGETHER;
        any |= changed;
        fresh[i] = s->fresh[i] > time;
        s->now[i] = words[i];
    }
    s->known = true;
    s->aircraft = aircraft;
    *text = 0;
    if (!any) return false;
    if (fresh[STATUS_TRIM_PITCH] && fresh[STATUS_TRIM_RUDDER] &&
        !words[STATUS_TRIM_PITCH] && !words[STATUS_TRIM_RUDDER]) {
        add(text, size, "Trim: centered");
        fresh[STATUS_TRIM_PITCH] = fresh[STATUS_TRIM_RUDDER] = false;
    }
    /* To jettison everything the game also sets count and interval. */
    if (fresh[STATUS_RELEASE] && !words[STATUS_RELEASE])
        fresh[STATUS_RIPPLE] = fresh[STATUS_INTERVAL] = false;
    for (int i = 0; i < STATUS_WORDS; ++i) {
        char more[48];
        if (!fresh[i]) continue;
        describe(i, words, more, sizeof more);
        if (*more) add(text, size, more);
    }
    return *text != 0;
}

bool status_notice_key(struct status_notice *s, unsigned vk, bool down, char *text, size_t size)
{
    int which;
    if (vk == 0x10) s->shift = down;
    if (!down || !s->known) return false;
    int trimmed = s->shift ? STATUS_TRIM_RUDDER : STATUS_TRIM_PITCH;
    switch (vk) {
    case 0xba: which = STATUS_CHAFF; break;
    case 0xde: which = STATUS_FLARES; break;
    case 0xdb:
    case 0xdd: which = trimmed; break;
    case 0xdc:
        if (s->now[STATUS_TRIM_PITCH] || s->now[STATUS_TRIM_RUDDER]) return false;
        which = STATUS_TRIM_PITCH;
        break;
    default: return false;
    }
    int value = s->now[which];
    if (which <= STATUS_TRIM_RUDDER ? vk != 0xdc && value != (vk == 0xdb ? TRIM_LIMIT : -TRIM_LIMIT) : value > 0)
        return false;
    describe(which, s->now, text, size);
    return true;
}
