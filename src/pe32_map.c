/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "pe32_map.h"

#include "host_input.h"
#include "pe32_goals.h"
#include "pe32_replay.h"
#include "pe32_wnd.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;

/* Addresses in A10Sim.dll, and functions in its records (docs/live-map.md). */
enum {
    WAYINFO = 0xbe62c, SIMINFO = 0xb11cc, MAPINFO = 0xc3348, SCENARIO = 0xbe5f8,
    DATABASE = 0xb1ab8, LOCAL_PERSON = 0xc32a8, LABELS = 0xbe3f0,
    SCAN_CHITS = 0x32690, GET_NAME = 0x13630, FIND_PERSON = 0x74cd0, FIND_UNIT = 0x1dc30,
    UNITS = 0xbe5f4, UNITS_COUNT = 0xbe5f0,
    SET_AUTOPILOT = 0x5b830
};
enum {
    WAY_UNIT = 0x14, WAY_MAY_EDIT = 0x18, WAY_GET_SCRIPT = 0x20, WAY_SET_SCRIPT = 0x24,
    WAY_GET_POINTS = 0x28, WAY_SET_POINTS = 0x2c, WAY_NEXT = 0x30, WAY_SET_AUTOPILOT = 0x38,
    WAY_GET_AUTOPILOT = 0x3c
};
enum {
    SIM_SPEED = 0x4a, SIM_HAUNT = 0x126, SIM_EXORCISE = 0x12a, SIM_MAY_VISIT = 0x12e, SIM_MAY_EMBARK = 0x132,
    SIM_EMBARK = 0x152, SIM_VISIT = 0x136,
    SIM_UNVISIT = 0x13a, SIM_IS_FRIENDLY = 0x13e
};
enum { MAP_CHIT = 0x14, MAP_CHIT_DELETED = 0x18 };

typedef u32 (__attribute__((cdecl)) *call0)(void);
typedef u32 (__attribute__((cdecl)) *call1)(u32);
typedef u32 (__attribute__((cdecl)) *call2)(u32, u32);
typedef u32 (__attribute__((cdecl)) *call3)(u32, u32, u32);

enum { RECORDS = 2048, SCRIPT_TOKENS = 255 };

static u8 *sim;
static int open_map, tell;
static u32 since_report;
static u32 records[RECORDS][4];
static unsigned first_record, record_count;
static u32 order_words[LIVE_ORDER_LIMIT];
static u32 done, viewed, own_person, own_user;
static u32 report[3 + LIVE_WORD_LIMIT];
enum { PARKED = 40 };      /* knots */
static u32 report_size, report_units, player, player_knots;

static u32 load(u32 address)
{
    return *(const u32 __attribute__((aligned(1), may_alias)) *)address;
}

static void store(u32 address, u32 value)
{
    *(u32 __attribute__((aligned(1), may_alias)) *)address = value;
}

static u32 global(u32 offset)
{
    return load((u32)sim + offset);
}

static u32 way(u32 slot)
{
    return load(global(WAYINFO) + slot);
}

static u32 siminfo(u32 slot)
{
    return load(global(SIMINFO) + slot);
}

static u32 local_person(void)
{
    return ((call1)((u32)sim + FIND_PERSON))(global(LOCAL_PERSON));
}

static u32 find_unit(u32 unit)
{
    return ((u32 (__attribute__((fastcall)) *)(u32, u32, u32))((u32)sim + FIND_UNIT))(
        global(DATABASE), 0, unit);
}

static int unit_exists(u32 unit)
{
    return find_unit(unit) != 0;
}

static void show(int open)
{
    if (!open && open_map) {
        *(u16 *)(global(SIMINFO) + SIM_SPEED) = 1;
    }
    open_map = open;
}

int pe32_map_full(void)
{
    return record_count > RECORDS - 16;
}

void pe32_map_loaded(void)
{
    record_count = 0;
    open_map = 0;
    since_report = 0;
    tell = 1;
}

void pe32_map_record(const u32 record[4])
{
    if (record_count == RECORDS) return;
    u32 *to = records[(first_record + record_count++) % RECORDS];
    for (int i = 0; i < 4; ++i) to[i] = record[i];
}

/* The number of words with TOKENS tokens, or 0 if they need more than LIMIT. */
static u32 script_size(const u32 *words, u32 tokens, u32 limit)
{
    u32 at = 0;
    while (tokens--) {
        if (at >= limit) return 0;
        u32 arguments = words[at] >> 16;
        if (arguments > limit - at - 1) return 0;
        at += 1 + arguments;
    }
    return at;
}

static void set_path(u32 unit, const u32 *words, u32 count)
{
    u32 old_points, old_current = 0;
    if (count < 3) return;
    u32 current = words[0], points = words[1], tokens = words[2];
    if (!points || points > LIVE_POINT_LIMIT || current > points || tokens > SCRIPT_TOKENS ||
        3 + 3 * points > count) return;
    const u32 *script = words + 3 + 3 * points;
    if (script_size(script, tokens, count - 3 - 3 * points) != count - 3 - 3 * points) return;
    ((call2)way(WAY_GET_POINTS))((u32)&old_points, (u32)&old_current);
    ((call3)way(WAY_SET_POINTS))((u32)(words + 3), current, points);
    if (tokens) ((call2)way(WAY_SET_SCRIPT))((u32)script, tokens);
    /* An aircraft at the end of its path flies on without an autopilot. */
    if (!old_current && current && unit != player) ((call1)way(WAY_SET_AUTOPILOT))(1);
}

static void to_cockpit(void)
{
    if (!viewed) return;
    viewed = 0;
    tell = 1;
    ((call1)siminfo(SIM_UNVISIT))(own_user);
    /* The view is black now. It becomes the cockpit when the person gets a
     * user, but they still have this one. */
    ((call1)siminfo(SIM_EXORCISE))(own_person);
    ((call2)siminfo(SIM_HAUNT))(own_user, own_person);
}

static void view(u32 unit)
{
    u32 person = local_person();
    if (!person || !(u16)((call1)siminfo(SIM_MAY_VISIT))(unit)) return;
    if (viewed) {
        ((call1)siminfo(SIM_UNVISIT))(own_user);
    } else {
        /* A visit takes the player out of the local person. */
        own_person = global(LOCAL_PERSON);
        own_user = load(person + 0xe);
    }
    ((call2)siminfo(SIM_VISIT))(own_user, unit);
    viewed = unit;
    tell = 1;
}

/* Bit 0: the autopilot in the cockpit, bit 1: it follows the path. Without
 * bit 0 the aircraft obeys the stick. Returns 0 if UNIT is no aircraft. */
static u32 autopilot_flags(u32 unit)
{
    u32 found = find_unit(unit);
    return found && (*(const u16 *)(found + 0x88) & 0xf800) == 0x800 ? found + 0x188 : 0;
}

/* For UNIT, which has to be the unit of the way functions. They change only
 * bit 1 if a person with a view flies it. */
static void set_autopilot(u32 unit, u32 on)
{
    ((call1)way(WAY_SET_AUTOPILOT))(on);
    if (unit == player && autopilot_flags(unit)) {
        ((u32 (__attribute__((fastcall)) *)(u32, u32, u32))((u32)sim + SET_AUTOPILOT))(
            find_unit(unit), 0, on);
    }
}

static void take_over(u32 unit)
{
    u32 left = player, knots = player_knots;
    if (unit == left || !(u16)((call1)siminfo(SIM_MAY_EMBARK))(unit)) return;
    to_cockpit();
    u32 person = global(LOCAL_PERSON), found = local_person();
    u32 user = found ? load(found + 0xe) : 0;
    if (!user) return;
    /* The view and the controls stay with the old aircraft until the person
     * gets the user again. */
    ((call1)siminfo(SIM_EXORCISE))(person);
    ((call2)siminfo(SIM_EMBARK))(person, unit);
    ((call2)siminfo(SIM_HAUNT))(user, person);
    player = unit;
    tell = 1;
    /* An aircraft in flight needs a new pilot. This creates one, but the
     * autopilot is only switched on if it was off. */
    if (knots > PARKED && left && autopilot_flags(left)) {
        u32 before = way(WAY_UNIT);
        store(global(WAYINFO) + WAY_UNIT, left);
        ((call1)way(WAY_SET_AUTOPILOT))(0);
        ((call1)way(WAY_SET_AUTOPILOT))(1);
        store(global(WAYINFO) + WAY_UNIT, before);
    }
}

static void carry_out(const u32 record[4], const u32 *words)
{
    u32 order = record[1] & 0xff, count = record[1] >> 8, unit = record[2], value = record[3];
    ++done;
    if (order == LIVE_COCKPIT) {
        to_cockpit();
    } else if (order == LIVE_SET_SPEED) {
        if (value == 1 || value == 2) *(u16 *)(global(SIMINFO) + SIM_SPEED) = (u16)value;
    } else if (!unit_exists(unit)) {
        return;
    } else if (order == LIVE_VIEW) {
        view(unit);
    } else if (order == LIVE_TAKE_OVER) {
        take_over(unit);
    } else {
        u32 before = way(WAY_UNIT);
        store(global(WAYINFO) + WAY_UNIT, unit);
        if ((u16)((call0)way(WAY_MAY_EDIT))()) {
            if (order == LIVE_SET_PATH) set_path(unit, words, count);
            if (order == LIVE_NEXT) ((call0)way(WAY_NEXT))();
            if (order == LIVE_SET_AUTOPILOT) set_autopilot(unit, value != 0);
        }
        store(global(WAYINFO) + WAY_UNIT, before);
    }
}

static int ready(u8 *image)
{
    sim = image;
    return global(WAYINFO) && global(SIMINFO) && global(MAPINFO) && global(SCENARIO) &&
           global(DATABASE);
}

void pe32_map_orders(u8 *image)
{
    static u32 count;
    if (!ready(image)) return;
    for (; record_count; first_record = (first_record + 1) % RECORDS, --record_count) {
        const u32 *record = records[first_record];
        pe32_replay_order(record);
        if (record[0] == INPUT_OPTION) {
            show(record[2] != 0);
            continue;
        }
        if (record[0] == INPUT_LIVE_DATA) {
            for (int i = 1; i < 4 && count < LIVE_ORDER_LIMIT; ++i)
                order_words[count++] = record[i];
            continue;
        }
        /* The last record can be longer than the order. */
        if (record[1] >> 8 <= count && count <= (record[1] >> 8) + 2) {
            carry_out(record, order_words);
        } else {
            ++done;
        }
        count = 0;
    }
    if (viewed && !unit_exists(viewed)) to_cockpit();
}

/* ChitDope, see docs/live-map.md. */
static void __attribute__((cdecl)) add_unit(const u8 *chit, const char *unused)
{
    (void)unused;
    u32 *u = report + 3 + report_size;
    if (report_units == LIVE_UNIT_LIMIT ||
        report_size + LIVE_UNIT_WORDS > LIVE_WORD_LIMIT) return;
    for (int i = 0; i < LIVE_UNIT_WORDS; ++i) u[i] = 0;
    u32 at = (u32)chit;
    u[LIVE_NUMBER] = load(at + 4);
    u[LIVE_SIDE] = *(const u16 *)(at + 0xa);
    u[LIVE_X] = load(at + 0x20);
    u[LIVE_Y] = load(at + 0x24);
    u[LIVE_Z] = 0u - load(at + 0x28);
    u[LIVE_AHEAD_X] = (u32)(s32)(int16_t)load(at + 0x1a);
    u[LIVE_AHEAD_Z] = (u32)(s32)(int16_t)load(at + 0x1e);
    u[LIVE_KNOTS] = load(at + 0x2c);
    if (load(at + 0x30) && load(at + 0x30) == local_person()) {
        player = u[LIVE_NUMBER];
        player_knots = u[LIVE_KNOTS];
        u[LIVE_FLAGS] = LIVE_PLAYER;
    }
    const char *name = (const char *)((u32 (__attribute__((stdcall)) *)(u32))
                                      ((u32)sim + GET_NAME))(*(const u16 *)(at + 8));
    for (int i = 0; name && name[i] && i < 11; ++i) ((char *)(u + LIVE_NAME))[i] = name[i];
    report_size += LIVE_UNIT_WORDS;
    ++report_units;
}

static void __attribute__((cdecl)) ignore_unit(u32 unit)
{
    (void)unit;
}

static void scan_units(void (__attribute__((cdecl)) *found)(const u8 *, const char *))
{
    u32 map = global(MAPINFO);
    u32 chit = load(map + MAP_CHIT), deleted = load(map + MAP_CHIT_DELETED);
    store(map + MAP_CHIT, (u32)found);
    store(map + MAP_CHIT_DELETED, (u32)ignore_unit);
    ((void (__attribute__((fastcall)) *)(u32))((u32)sim + SCAN_CHITS))(global(SCENARIO));
    store(map + MAP_CHIT, chit);
    store(map + MAP_CHIT_DELETED, deleted);
}

/* The number, position and direction of all units. SCAN_CHITS would change
 * the flight: it finds units by chance, marks them as seen and notes the time. So
 * go through its list without it. What is created on the way, such as a flare,
 * gets a handle that also depends on what was drawn. */
u32 pe32_map_sum(u8 *image)
{
    /* Its handle, its pose and its position. */
    static const u8 fields[] = {0x40, 0x10, 0x14, 0x18, 0x1c, 0x20, 0x24, 0x28, 0x2c};
    u32 sum = 2166136261u;
    if (!ready(image)) return sum;
    u32 at = global(UNITS), count = global(UNITS_COUNT) & 0xffff;
    for (; at && count; --count, at += 6) {
        u32 unit = find_unit(load(at));
        if (!unit || load(unit + 0xc) & 0x10000) continue;     /* gone */
        for (unsigned i = 0; i < sizeof fields; ++i) {
            u32 value = load(unit + fields[i]);
            if (fields[i] == 0x40 && value >= 0x10000000u) value = 0;
            sum = (sum ^ value) * 16777619u;
        }
    }
    return sum;
}

/* Complete U, which is already in the report, and append its path at AT. */
static u32 add_path(u32 *u, u32 at)
{
    u32 points = 0, script = 0, current = 0;
    store(global(WAYINFO) + WAY_UNIT, u[LIVE_NUMBER]);
    if ((u16)((call1)siminfo(SIM_IS_FRIENDLY))(u[LIVE_NUMBER])) u[LIVE_FLAGS] |= LIVE_FRIEND;
    if ((u16)((call1)siminfo(SIM_MAY_VISIT))(u[LIVE_NUMBER])) u[LIVE_FLAGS] |= LIVE_VISIBLE;
    if (!(u16)((call0)way(WAY_MAY_EDIT))()) return at;
    u[LIVE_FLAGS] |= LIVE_EDITABLE;
    if (!(u[LIVE_FLAGS] & LIVE_PLAYER) &&
        (u16)((call1)siminfo(SIM_MAY_EMBARK))(u[LIVE_NUMBER])) u[LIVE_FLAGS] |= LIVE_FREE;
    u32 flags = autopilot_flags(u[LIVE_NUMBER]);
    if ((u16)((call0)way(WAY_GET_AUTOPILOT))() &&
        (!(u[LIVE_FLAGS] & LIVE_PLAYER) || (flags && load(flags) & 1))) {
        u[LIVE_FLAGS] |= LIVE_AUTOPILOT;
    }
    u32 count = (u8)((call2)way(WAY_GET_POINTS))((u32)&points, (u32)&current);
    u32 tokens = (u8)((call1)way(WAY_GET_SCRIPT))((u32)&script);
    if (!count || !points || count > LIVE_POINT_LIMIT || at + 3 * count > LIVE_WORD_LIMIT)
        return at;
    for (u32 i = 0; i < 3 * count; ++i) report[3 + at++] = load(points + 4 * i);
    u[LIVE_POINTS] = count;
    u[LIVE_CURRENT] = current;
    if (!tokens || !script) return at;
    u32 size = script_size((const u32 *)script, tokens, LIVE_WORD_LIMIT - at);
    for (u32 i = 0; i < size; ++i) report[3 + at++] = load(script + 4 * i);
    u[LIVE_TOKENS] = size ? tokens : 0;
    u[LIVE_SCRIPT_WORDS] = size;
    return at;
}

const u32 *pe32_map_report(u8 *image, u32 *size)
{
    static u32 units[LIVE_UNIT_LIMIT][LIVE_UNIT_WORDS];
    if (!ready(image)) return 0;
    if (!open_map && !tell && ++since_report < 30) return 0;
    since_report = 0;
    tell = 0;
    u32 *head = report + 3;
    head[LIVE_DONE] = done;
    head[LIVE_SYMBOLS] = load(global(DATABASE) + 0x404);
    head[LIVE_SPEED] = *(const u16 *)(global(SIMINFO) + SIM_SPEED);
    head[LIVE_VIEWED] = viewed;
    head[LIVE_RESULT] = (u32)pe32_wnd_mission_result();
    for (int i = 0; i < LIVE_POINT_LIMIT; ++i)
        head[LIVE_LABELS + i] = ((const u16 *)(sim + LABELS))[i];
    pe32_goals_report(sim, head);
    report_size = LIVE_HEAD;
    report_units = 0;
    if (open_map) {
        u32 before = way(WAY_UNIT);
        scan_units(add_unit);
        /* The paths go in between. */
        for (u32 i = 0; i < report_units * LIVE_UNIT_WORDS; ++i)
            units[i / LIVE_UNIT_WORDS][i % LIVE_UNIT_WORDS] = head[LIVE_HEAD + i];
        u32 at = LIVE_HEAD, i;
        for (i = 0; i < report_units && at + LIVE_UNIT_WORDS <= LIVE_WORD_LIMIT; ++i) {
            u32 *u = head + at;
            for (int k = 0; k < LIVE_UNIT_WORDS; ++k) u[k] = units[i][k];
            at = add_path(u, at + LIVE_UNIT_WORDS);
        }
        report_units = i;
        report_size = at;
        store(global(WAYINFO) + WAY_UNIT, before);
    }
    report[0] = LIVE_REPORT;
    report[1] = report_size;
    report[2] = report_units;
    *size = 3 + report_size;
    return report;
}
