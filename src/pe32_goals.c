/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "pe32_goals.h"

#include "live_map.h"
#include "pe32_theater.h"

typedef pe32_u8 u8;
typedef pe32_u32 u32;

#define THISCALL __attribute__((thiscall))
#define AT(va) (image + ((va) - 0x10000000u))
#define PTR(p) (*(u8 **)(p))
#define S16(p) (*(const short *)(p))
#define S32(p) (*(const int *)(p))

/* Cuba's scenarios by their table of functions, and whether their victory test
 * takes an object that it cannot find for a destroyed one. The others ask the
 * list of destroyed scenery. docs/live-map.md */
static const struct { u32 table; u8 number, gone_is_dead; } classes[] = {
    {0x1009aa80, 0, 0}, {0x100997c0, 1, 0}, {0x1009cb18, 2, 1}, {0x1009c460, 3, 0},
    {0x1009b650, 4, 0}, {0x1009a410, 5, 0}, {0x1009dd20, 6, 1}, {0x1009c8c8, 7, 1},
    {0x1009bd00, 8, 1}, {0x1009ac80, 9, 0}, {0x10099b90, 10, 0}, {0x1009dca8, 11, 0},
    {0x10099758, 18, 0}, {0x1009cab0, 19, 0}, {0x1009c3a0, 20, 0}, {0x1009b458, 21, 1},
};

/* The simulator's estimate of a distance on the map. */
static int near(const u8 *object, const u8 *place, unsigned limit)
{
    unsigned d[2];
    for (int i = 0; i < 2; ++i) {
        int a = S32(object + 0x24 + 8 * i), b = S32(place + 8 * i);
        d[i] = a < b ? (unsigned)b - (unsigned)a : (unsigned)a - (unsigned)b;
    }
    return d[0] < d[1] ? d[0] / 4 + d[1] < limit : d[1] / 4 + d[0] < limit;
}

static void count_cuba(u8 *image, u32 *head, int number, int gone_is_dead)
{
    const short *types = (const short *)AT(0x100be238u);
    const u8 *token = PTR(AT(0x100be624u));
    for (int count = S16(AT(0x100be620u)); token && count > 0; --count, token += 6) {
        u32 ordinal = *(const u32 *)token;
        int type = 1;
        while (type <= LIVE_TOKEN_KINDS && types[type] != S16(token + 4)) ++type;
        if (type > LIVE_TOKEN_KINDS) continue;
        u8 *object = ((u8 *(THISCALL *)(void *, u32))AT(0x1001dc30u))(
            PTR(AT(0x100b1ab8u)), ordinal);
        int dead = object ? object[0xe] & 1 : gone_is_dead ||
                   ((short (*)(u32))AT(0x10047130u))(ordinal);
        ++head[(dead ? LIVE_DEAD : LIVE_ALIVE) + type - 1];
        if (dead || !object || type != 1) continue;
        if (number == 1) head[LIVE_SPECIAL] += near(object, AT(0x100a43d8u), 0x19c80);
        if (number == 2) head[LIVE_SPECIAL] += S32(object + 0xbc) != 0;    /* has a path */
        if (number == 3) head[LIVE_SPECIAL] += S32(object + 0x24) > 0x240a07;
    }
}

static void count_mac(u32 *head, const struct a10_scenario *scenario, const struct a10_tally *t)
{
    head[LIVE_SCENARIO] = LIVE_MAC(scenario->theater, scenario->number);
    for (int i = 0; i < LIVE_TOKEN_KINDS; ++i) {
        head[LIVE_ALIVE + i] = (u32)t->alive[i + 1];
        head[LIVE_DEAD + i] = (u32)t->dead[i + 1];
    }
    /* Only one of them is counted in a mission. */
    head[LIVE_SPECIAL] = (u32)(t->taxiing + t->stopped + t->passed + t->landed);
}

void pe32_goals_report(u8 *image, u32 *head)
{
    struct a10_tally tally;
    const struct a10_scenario *mac = pe32_theater_tally(&tally);
    const u8 *scenario = PTR(AT(0x100be5f8u));
    for (int i = LIVE_SCENARIO; i < LIVE_HEAD; ++i) head[i] = 0;
    if (mac) {
        count_mac(head, mac, &tally);
        return;
    }
    for (unsigned i = 0; scenario && i < sizeof classes / sizeof *classes; ++i) {
        if (PTR(scenario) != AT(classes[i].table)) continue;
        head[LIVE_SCENARIO] = LIVE_CUBA + classes[i].number;
        count_cuba(image, head, classes[i].number, classes[i].gone_is_dead);
    }
}
