/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "pe32_panel.h"
#include "live_frame.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

/* Addresses in A10Sim.dll (docs/renderer-vr.md). */
enum { CONSTRUCT = 0xbd50, UPDATE = 0xc540, DRAW_ART = 0x750e0, PANEL_CLASS = 0x99990,
       DATA = 0xa4000, DATA_BYTES = 134696, RECTS = 0xa47f8, GLASS = 0xa4410, CENTRES = 0xa4470,
       ORIGIN = 0xbf03c, PITCH = 0xbeec0, RANDOM = 0xc1c18, RANDOM_BYTES = 0xe0 };
/* Of a panel. */
enum { PANEL_BYTES = 0x1bfa, OUTLINE = 8, SCREEN = 0x28, COCKPIT = 0x2c, ART = 0x32,
       WITH_HUD = 0x4e, LOWER = 0x50, FIRST = 0x52 };
/* Of the other objects. */
enum { SCREEN_BYTES = 0x68, SCREEN_PIXELS = 2, SCREEN_PITCH = 6, SCREEN_TIER = 0x18,
       COCKPIT_BYTES = 0x1e0, COCKPIT_SEAT = 0x17a, COCKPIT_TV = 0x17e,
       SEAT_BYTES = 0xf0, SEAT_AIRCRAFT = 0xec,
       AIRCRAFT_BYTES = 0x534, CHANGED = 0x184, CHANGED_TV = 0x240000,
       STATIONS = 0x222, STATIONS_BYTES = 11 * 0x18, TV_MODE = 0x4ca,
       CONTACTS = 0x4d4, CONTACT_COUNT = 0x4d8, WARNER = 0x4d2, ATTITUDE = 0x10 };
/* Radar warnings: what WARNER has, the screen of the panel, its six lines for
 * the test, whether it shows that one is locked on, and how far the test is.
 * Of a contact: when it was last seen, how near, what it is, and where. */
enum { WARNER_ON = 1, WARNER_TEST = 0x20, SCOPE = 0x14e8, SCOPE_TEST = 0x30, SCOPE_LOCKED = 0xa8,
       TEST_TIME = 0xbe9a8, CONTACT_BYTES = 0x14, SEEN = 4, FAR = 8, KIND = 9, BEARING = 0x12,
       ANGLES = 0x45c40, WORLD = 0xbe5f8, WORLD_TIME = 0x344, FORGET = 0xbe39c };

/* Needles: the methods that turn one, the calls of the routine that draws the
 * line, and those that place the two hands of the altimeter. */
enum { DIRECTION = 0x44250, LINE = 0x6eb00, PLACE = 0x4ccd0,
       CENTRE = 0x1e, LENGTH = 0x1c, INNER = 0x26, SHOWN = 0x1a };
static const struct { u32 slot, method; u8 inner, swapped; } TURNS[] = {
    {0x9b7fc, 0x4cbc0, 0, 0}, {0x9b814, 0x4d080, 1, 0},
    {0x9b82c, 0x4d2f0, 1, 1}, {0x9b8fc, 0x4ce30, 0, 1},
};
static const u32 LINES[] = {0x4cc46, 0x4ccad, 0x4ceb4, 0x4d132, 0x4d39e}, PLACES[] = {0x4e347, 0x4e35f};

/* Pictures with several states, in the order of vr_protocol.h. */
enum { LAMP_CLASS = 0x9b7b8, STATE = 8 };
/* The ball of the horizon, and what it was last drawn for. */
enum { BALL = 0x13aa, BALL_ART = 0x12, BALL_PITCH = 0x2a, BALL_ROLL = 0x2c };
/* What the forces did to the speed of the aircraft in the last step, without
 * gravity, which is of the WORLD. At rest the game leaves that as it was. */
enum { AXIS_RIGHT = 0x12, AXIS_UP = 0x18, GAINED = 0x142, GRAVITY = 0x2cc, MOTION = 0xc4, AT_REST = 1 };
/* Counters: the height in tenths, the call that gives the fuel gauge its total,
 * and shorts of the aircraft, the last one a byte, in the order of vr_protocol.h. */
enum { HEIGHT = 0x28, FUEL_CALL = 0xd698, FUEL = 0x4e730 };
static const u16 COUNTS[] = {0x226, 0x22e, 0x230, 0x21a, 0x21c, 0x232};
/* Signed bytes of the aircraft, in the order of vr_protocol.h. */
static const u16 HELD[] = {0x23c, 0x23e, 0x240, 0x2c3, 0x2d5};
/* Objects of the same class for the lamps in the order of vr_protocol.h: single
 * ones, rows with a step, and four for each station. Then the labels of those. */
static const u16 FIRE[] = {0x706, 0x722, 0x73e};
static const u16 LAMPS[LAMP_RWR] = {0x776, 0x792, 0x7ca, 0x7ae, 0xcda, 0x60a, 0x872, 0x7e6, 0x75a, 0x83a};
enum { LAMP_STEP = 0x1c, RWR_ROW = 0x97a, HUD_ROW = 0xc4e, STATION_LAMPS = 0xd0c, STATION_STEP = 0x86,
       LABELS = 0x12b8, LABEL_STEP = 0x16 };
/* The lights of the gear and of the angle of attack do not keep their state, so
 * it is taken from the calls that set it. */
enum { SET_GEAR = 0x4bb30, GEAR_CALL = 0xd519, SET_ATTACK = 0x4bea0 };
static const u32 ATTACK_CALLS[] = {0xcf65, 0xd534};
static const u16 SWITCHES[] = {0x5b6, 0x5ee, 0x65e, 0x67a, 0x6b2};

static struct {
    int hidden;                 /* in our picture. -1: this cannot be done */
    int count, fuel;
    u32 gear, attack;           /* as the game has them */
    const u8 *objects[VR_NEEDLES];
    struct vr_needle list[VR_NEEDLES];
} needles;

static struct {
    u8 *image;
    const u8 *shown;            /* the game's panel of the last update */
    const u8 *cockpit;
    u32 changed;
    int ready, fresh, top, down, width, height, glass;
    u32 origin, pitch;
    struct vr_contact contacts[VR_CONTACTS];
    short heading;              /* to the left */
    short force[2];             /* to the right and up */
    /* The game must not find out. Everything that an update writes to is a
     * copy, except for the few globals that are put back. */
    u8 panel[PANEL_BYTES + 2], screen[SCREEN_BYTES], cockpit_copy[COCKPIT_BYTES],
       seat[SEAT_BYTES], aircraft[AIRCRAFT_BYTES], stations[STATIONS_BYTES];
    u8 pixels[PE32_PANEL_WIDTH * PE32_PANEL_HEIGHT], mask[PE32_PANEL_WIDTH * PE32_PANEL_HEIGHT];
} whole __attribute__((aligned(16)));

static u32 load(const u8 *at)
{
    return *(const u32 __attribute__((aligned(1), may_alias)) *)at;
}

static int load16(const u8 *at)
{
    return *(const int16_t __attribute__((aligned(1), may_alias)) *)at;
}

static void store(u8 *at, u32 value)
{
    *(u32 __attribute__((aligned(1), may_alias)) *)at = value;
}

static void store16(u8 *at, int value)
{
    *(int16_t __attribute__((aligned(1), may_alias)) *)at = (int16_t)value;
}

static void copy(u8 *to, const u8 *from, u32 size)
{
    __asm__ volatile("rep movsb" : "+D"(to), "+S"(from), "+c"(size) : : "memory");
}

static void fill(u8 *to, u8 value, u32 size)
{
    __asm__ volatile("rep stosb" : "+D"(to), "+c"(size) : "a"(value) : "memory");
}

/* Remember where a needle of our panel points: ANGLE is more exact than the
 * pixels that the game takes. */
static void turn(const u8 *needle, u32 angle, int inner, int swapped)
{
    typedef void (__attribute__((cdecl)) *finder)(u32, short *, short *);
    short a, b;
    int i = 0;
    if (needle < whole.panel || needle >= whole.panel + PANEL_BYTES) return;
    while (i < needles.count && needles.objects[i] != needle) ++i;
    if (i == VR_NEEDLES) return;
    if (i == needles.count) needles.objects[needles.count++] = needle;
    ((finder)(whole.image + DIRECTION))(angle, &a, &b);
    needles.list[i] = (struct vr_needle){
        (short)load16(needle + CENTRE), (short)load16(needle + CENTRE + 2),
        swapped ? b : (short)-a, swapped ? a : b,
        (short)(inner ? load16(needle + INNER) : 0), (short)load16(needle + LENGTH)};
}

#define TURN(I) \
    static void __attribute__((thiscall)) turn_##I(u8 *needle, u32 angle) \
    { \
        typedef void (__attribute__((thiscall)) *method)(u8 *, u32); \
        turn(needle, angle, TURNS[I].inner, TURNS[I].swapped); \
        ((method)(whole.image + TURNS[I].method))(needle, angle); \
    }
TURN(0) TURN(1) TURN(2) TURN(3)

static int __attribute__((thiscall)) place(u8 *needle, u32 angle, short *x, short *y)
{
    typedef int (__attribute__((thiscall)) *method)(u8 *, u32, short *, short *);
    turn(needle, angle, 0, 0);
    return ((method)(whole.image + PLACE))(needle, angle, x, y);
}

static void __attribute__((cdecl)) line(u32 pixels, u32 pitch, u32 x0, u32 y0, u32 x1, u32 y1)
{
    typedef void (__attribute__((cdecl)) *drawer)(u32, u32, u32, u32, u32, u32);
    if (needles.hidden <= 0 || pixels != whole.origin)
        ((drawer)(whole.image + LINE))(pixels, pitch, x0, y0, x1, y1);
}

static void __attribute__((thiscall)) fuel(u8 *gauge, u32 left, u32 right, u32 total)
{
    typedef void (__attribute__((thiscall)) *method)(u8 *, u32, u32, u32);
    if (gauge >= whole.panel && gauge < whole.panel + PANEL_BYTES) needles.fuel = (int)total;
    ((method)(whole.image + FUEL))(gauge, left, right, total);
}

static void __attribute__((thiscall)) set_gear(u8 *lights, u32 state)
{
    typedef void (__attribute__((thiscall)) *method)(u8 *, u32);
    if (lights >= whole.panel && lights < whole.panel + PANEL_BYTES) needles.gear = state;
    ((method)(whole.image + SET_GEAR))(lights, state);
}

static void __attribute__((thiscall)) set_attack(u8 *lights, u32 state)
{
    typedef void (__attribute__((thiscall)) *method)(u8 *, u32);
    if (lights >= whole.panel && lights < whole.panel + PANEL_BYTES) needles.attack = state;
    ((method)(whole.image + SET_ATTACK))(lights, state);
}

static int calls(const u8 *at, const u8 *target)
{
    return at[0] == 0xe8 && load(at + 1) == (u32)target - (u32)(at + 5);
}

static void install_needles(u8 *image)
{
    static void (__attribute__((thiscall)) *const turns[])(u8 *, u32) = {turn_0, turn_1, turn_2, turn_3};
    needles.hidden = -1;
    for (u32 i = 0; i < 4; ++i)
        if (load(image + TURNS[i].slot) != (u32)(image + TURNS[i].method)) return;
    for (u32 i = 0; i < 5; ++i) if (!calls(image + LINES[i], image + LINE)) return;
    for (u32 i = 0; i < 2; ++i) if (!calls(image + PLACES[i], image + PLACE)) return;
    if (!calls(image + FUEL_CALL, image + FUEL)) return;
    if (!calls(image + GEAR_CALL, image + SET_GEAR)) return;
    for (u32 i = 0; i < 2; ++i) if (!calls(image + ATTACK_CALLS[i], image + SET_ATTACK)) return;
    store(image + GEAR_CALL + 1, (u32)set_gear - (u32)(image + GEAR_CALL + 5));
    for (u32 i = 0; i < 2; ++i)
        store(image + ATTACK_CALLS[i] + 1, (u32)set_attack - (u32)(image + ATTACK_CALLS[i] + 5));
    store(image + FUEL_CALL + 1, (u32)fuel - (u32)(image + FUEL_CALL + 5));
    for (u32 i = 0; i < 4; ++i) store(image + TURNS[i].slot, (u32)turns[i]);
    for (u32 i = 0; i < 5; ++i) store(image + LINES[i] + 1, (u32)line - (u32)(image + LINES[i] + 5));
    for (u32 i = 0; i < 2; ++i) store(image + PLACES[i] + 1, (u32)place - (u32)(image + PLACES[i] + 5));
    needles.hidden = 0;
}

int pe32_panel_install(u8 *image)
{
    /* sub esp,0x4c; push ebx..ebp; mov eax,[ecx+0x2c] */
    if (load(image + UPDATE) != 0x534cec83u || load(image + UPDATE + 4) != 0x8b555756u ||
        load(image + PANEL_CLASS + 0x10) != (u32)(image + UPDATE)) return -1;
    whole.image = image;
    install_needles(image);
    return 0;
}

static const u8 *aircraft_of(const u8 *panel)
{
    const u8 *cockpit = (const u8 *)load(panel + COCKPIT);
    const u8 *seat = cockpit ? (const u8 *)load(cockpit + COCKPIT_SEAT) : 0;
    return seat ? (const u8 *)load(seat + SEAT_AIRCRAFT) : 0;
}

/* The game erases a needle only when it moves. Take the lines of all out of
 * our picture, or put them back, and leave the needles as shown. */
static void hide_needles(int hide)
{
    typedef void (__attribute__((thiscall)) *eraser)(u8 *);
    if (needles.hidden < 0 || needles.hidden == hide) return;
    needles.hidden = hide;
    for (u32 at = 0; at + 0x2c <= PANEL_BYTES; at += 2) {
        u8 *needle = whole.panel + at;
        u32 class = load(needle) - (u32)whole.image, i = 0;
        while (i < 4 && class != TURNS[i].slot - 0x14) ++i;
        if (i == 4 || !load16(needle + SHOWN)) continue;
        if (hide) {
            ((eraser)load((u8 *)load(needle) + 0xc))(needle);
            store16(needle + SHOWN, 1);
        } else {
            const u8 *from = needle + (TURNS[i].inner ? 0x28 : CENTRE);
            line(whole.origin, (u32)whole.width, (u32)load16(from), (u32)load16(from + 2),
                 (u32)load16(needle + 0x22), (u32)load16(needle + 0x24));
        }
    }
    store16(whole.panel + FIRST, 1);
}

void pe32_panel_before(const u8 *panel)
{
    const u8 *aircraft = aircraft_of(panel);
    whole.changed = aircraft ? load(aircraft + CHANGED) : 0;
}

/* Copies of what the panel looks at. No contacts and no TV: those have state
 * of their own, and the game shows them in both of its views. */
static int copy_state(const u8 *panel)
{
    const u8 *cockpit = (const u8 *)load(panel + COCKPIT), *aircraft = aircraft_of(panel);
    if (!aircraft) return 0;
    copy(whole.cockpit_copy, cockpit, COCKPIT_BYTES);
    copy(whole.seat, (const u8 *)load(cockpit + COCKPIT_SEAT), SEAT_BYTES);
    copy(whole.aircraft, aircraft, AIRCRAFT_BYTES);
    store(whole.cockpit_copy + COCKPIT_SEAT, (u32)whole.seat);
    store(whole.cockpit_copy + COCKPIT_TV, 0);
    store(whole.seat + SEAT_AIRCRAFT, (u32)whole.aircraft);
    if (load(aircraft + STATIONS)) {
        copy(whole.stations, (const u8 *)load(aircraft + STATIONS), STATIONS_BYTES);
        store(whole.aircraft + STATIONS, (u32)whole.stations);
    }
    store(whole.aircraft + CHANGED, whole.changed & ~(u32)CHANGED_TV);
    store(whole.aircraft + CONTACTS, 0);
    whole.aircraft[CONTACT_COUNT] = 0;
    whole.aircraft[TV_MODE] = 0;
    /* The two would count the time of the test twice. */
    whole.aircraft[WARNER] &= (u8)~WARNER_TEST;
    return 1;
}

static void draw_art(void)
{
    typedef void (__attribute__((cdecl)) *art_drawer)(u32, const short *, u8 *, u32, const short *);
    const short all[4] = {0, 0, (short)whole.height, (short)whole.width};
    ((art_drawer)(whole.image + DRAW_ART))(load(whole.panel + ART), all, whole.pixels,
                                           (u32)whole.width, all);
}

/* What is not drawn is a window. */
static void draw_mask(int tier)
{
    u32 size = (u32)(whole.width * whole.height);
    fill(whole.pixels, 0, size);
    draw_art();
    for (u32 i = 0; i < size; ++i) whole.mask[i] = whole.pixels[i] ? LIVE_PANEL : LIVE_WORLD;
    fill(whole.pixels, 1, size);
    draw_art();
    for (u32 i = 0; i < size; ++i)
        if (whole.pixels[i] != 1) whole.mask[i] = LIVE_PANEL;
    /* The glass of the HUD as in FUN_1000c2d0. */
    const u8 *r = whole.image + GLASS + 8 * tier;
    whole.glass = 0;
    int top = load16(r), left = load16(r + 2), bottom = load16(r + 4), right = load16(r + 6);
    for (int y = 2; y < bottom - top; ++y) {
        int corner = y < 20 ? 20 - y : 0;
        for (int x = left + corner; x < right - corner; ++x) {
            u8 *m = whole.mask + (top + y) * whole.width + x;
            if (*m == LIVE_WORLD) *m = LIVE_GLASS, whole.glass = 1;
        }
    }
}

static int create(const u8 *panel)
{
    typedef void (__attribute__((thiscall)) *constructor)(u8 *, u8 *, u8 *, u32, u32, u32, u32, u32);
    static u8 data[DATA_BYTES];
    const u8 *screen = (const u8 *)load(panel + SCREEN);
    int tier = screen ? load16(screen + SCREEN_TIER) : -1;
    if (tier < 0 || tier > 3) return 0;
    /* Two places of the panel: top, left, bottom, right. */
    u8 *rects = whole.image + RECTS + 16 * tier;
    whole.width = load16(rects + 6);
    whole.height = load16(rects + 12);
    if (whole.width < 1 || whole.width > PE32_PANEL_WIDTH ||
        whole.height < 1 || whole.height > PE32_PANEL_HEIGHT) return 0;
    copy(whole.screen, screen, SCREEN_BYTES);
    store(whole.screen + SCREEN_PIXELS, (u32)whole.pixels);
    store16(whole.screen + SCREEN_PITCH, whole.width);
    fill(whole.panel, 0, sizeof whole.panel);
    needles.count = 0;
    needles.gear = needles.attack = 0;

    /* It makes itself the current one. Only its memory from the heap stays:
     * a little, once for each cockpit. */
    copy(data, whole.image + DATA, DATA_BYTES);
    store16(rects, 0);
    store16(rects + 2, 0);
    store16(rects + 4, whole.height);
    store16(rects + 6, whole.width);
    ((constructor)(whole.image + CONSTRUCT))(whole.panel, whole.screen, whole.cockpit_copy,
                                             load(panel + OUTLINE), 1, 1, 0, 0);
    whole.origin = load(whole.image + ORIGIN);
    whole.pitch = load(whole.image + PITCH);
    copy(whole.image + DATA, data, DATA_BYTES);

    store16(whole.panel + WITH_HUD, 0);
    store16(whole.panel + LOWER, 1);
    if (!load(whole.panel + ART)) return 0;
    draw_mask(tier);
    return 1;
}

/* As in FUN_100467a0, which draws them, but not in whole pixels. */
static void get_contacts(struct vr_contact *to)
{
    const u8 *aircraft = aircraft_of(whole.shown);
    fill((u8 *)to, 0, VR_CONTACTS * sizeof *to);
    if (!aircraft || !(aircraft[WARNER] & WARNER_ON)) return;
    if (aircraft[WARNER] & WARNER_TEST) {
        const u8 *at = whole.shown + SCOPE + SCOPE_TEST;
        for (u32 i = 0; i < 6 && load16(whole.image + TEST_TIME); ++i, at += CONTACT_BYTES) {
            u32 turn = (u32)at[FAR] << 8, from = (u32)(u16)load16(at + BEARING);
            to[i] = (struct vr_contact){(u16)-(from + (i & 1 ? 0 - turn : turn)), (u16)(i + 1),
                                        at[FAR] < 50 ? 50 : at[FAR], at[KIND] & CONTACT_FIRED};
        }
        return;
    }
    const u8 *at = (const u8 *)load(aircraft + CONTACTS);
    u32 now = load((const u8 *)load(whole.image + WORLD) + WORLD_TIME), used = 0;
    for (int i = 0; at && i < (signed char)aircraft[CONTACT_COUNT] && used < VR_CONTACTS; ++i, at += CONTACT_BYTES) {
        const u8 *who = (const u8 *)load(at);
        int age = (int)(now - load(at + SEEN)), kind = at[KIND];
        /* Not for the screen, too old, or gone. */
        if (!(kind & 0x20) || ((kind & 1) && age > 8) || age > load16(whole.image + FORGET) ||
            ((who[0xe] & 1) && (kind & 0x84))) continue;
        to[used++] = (struct vr_contact){(u16)(whole.heading - load16(at + BEARING)), (u16)((u32)who >> 1),
                                         at[FAR] < 50 ? 50 : at[FAR],
                                         kind & (CONTACT_FIRED | CONTACT_LOCKED)};
    }
}

/* Along an axis of the aircraft, in sixteenths: gravity is only about 51. */
static short along(const u8 *axis, const int force[3])
{
    int sum = 0;
    for (int i = 0; i < 3; ++i) sum += load16(axis + 2 * i) * force[i];
    sum >>= 10;
    return (short)(sum > 32767 ? 32767 : sum < -32767 ? -32767 : sum);
}

/* The wings, the engines or the ground carry the pilot, gravity does not. */
static void get_force(const u8 *aircraft)
{
    const u8 *world = (const u8 *)load(whole.image + WORLD);
    int force[3] = {0, load16(world + GRAVITY), 0};
    for (int i = 0; i < 3 && (aircraft[MOTION] & 3) != AT_REST; ++i) force[i] += load16(aircraft + GAINED + 2 * i);
    whole.force[0] = along(aircraft + AXIS_RIGHT, force);
    whole.force[1] = along(aircraft + AXIS_UP, force);
}

void pe32_panel_after(const u8 *panel, int wanted, int hide)
{
    typedef void (__attribute__((fastcall)) *method)(u8 *);
    typedef void (__attribute__((cdecl)) *finder)(const u8 *, short *, short *, short *);
    u8 *image = whole.image;
    if (!image) return;
    if (!wanted || load(panel) != (u32)image + PANEL_CLASS || !copy_state(panel)) {
        whole.shown = 0;
        whole.fresh = 0;
        return;
    }
    const u8 *cockpit = (const u8 *)load(panel + COCKPIT);
    if (whole.cockpit != cockpit) {
        whole.cockpit = cockpit;
        whole.shown = 0;
        whole.ready = create(panel);
    }
    if (!whole.ready) return;
    /* Some changes were told to nobody or to another panel. */
    if (whole.shown != panel) store16(whole.panel + FIRST, 1);
    whole.shown = panel;

    static u8 random[RANDOM_BYTES];
    u32 origin = load(image + ORIGIN), pitch = load(image + PITCH);
    copy(random, image + RANDOM, RANDOM_BYTES);
    store(image + ORIGIN, whole.origin);
    store(image + PITCH, whole.pitch);
    hide_needles(hide != 0);
    ((method)(image + UPDATE))(whole.panel);
    store(image + ORIGIN, origin);
    store(image + PITCH, pitch);
    copy(image + RANDOM, random, RANDOM_BYTES);

    int tier = load16(whole.screen + SCREEN_TIER), lower = load16(panel + LOWER);
    const u8 *centres = image + CENTRES + 40 * tier;
    whole.top = lower ? load16(image + RECTS + 16 * tier + 8) : 0;
    whole.down = lower ? load16(centres + 6) - load16(centres + 2) : 0;
    short nose, roll;
    ((finder)(image + ANGLES))(aircraft_of(panel) + ATTITUDE, &nose, &whole.heading, &roll);
    get_force(aircraft_of(panel));
    get_contacts(whole.contacts);
    whole.fresh = 1;
}

static int lit(u32 at)
{
    const u8 *lamp = whole.panel + at;
    return load(lamp) == (u32)whole.image + LAMP_CLASS && load16(lamp + STATE) == 1;
}

static void get_lamps(struct vr_lamps *to)
{
    /* Our copy has no contacts, no test of them and no TV. The buttons of that:
     * power, test, damage and TV. */
    const u8 *aircraft = aircraft_of(whole.shown);
    int tv = aircraft ? aircraft[TV_MODE] : 0, warner = aircraft ? aircraft[WARNER] : 0;
    if (!(warner & WARNER_ON)) warner = 0;
    fill((u8 *)to, 0, sizeof *to);
    for (u32 i = 0; i < VR_LAMPS; ++i) {
        int on = i < LAMP_RWR ? lit(LAMPS[i])
               : i == LAMP_RWR + 1 ? (warner & WARNER_TEST) != 0
               : i == LAMP_RWR + 2 ? warner && whole.shown[SCOPE + SCOPE_LOCKED]
               : i < LAMP_MFD ? lit(RWR_ROW + LAMP_STEP * (i - LAMP_RWR))
               : i < LAMP_HUD ? i == LAMP_MFD ? tv != 0 : i < LAMP_MFD + 4 && tv == (int)(LAMP_MFD + 4 - i)
               : i < LAMP_STATIONS ? lit(HUD_ROW + LAMP_STEP * (i - LAMP_HUD))
               : i < LAMP_FIRE ? lit(STATION_LAMPS + STATION_STEP * ((i - LAMP_STATIONS) / 4) + LAMP_STEP * ((i - LAMP_STATIONS) % 4))
               : i < LAMP_ATTACK ? lit(FIRE[i - LAMP_FIRE])
               : i < LAMP_GEAR_DOWN ? (int)(needles.attack >> (i - LAMP_ATTACK) & 1)
               /* Three bits for each: up, down and in motion. Down goes first. */
               : i < LAMP_GEAR_MOVES ? (int)(needles.gear >> (3 * (i - LAMP_GEAR_DOWN)) & 2)
               : (needles.gear >> (3 * (i - LAMP_GEAR_MOVES)) & 7) == 4;
        if (on) to->lit[i / 32] |= 1u << i % 32;
    }
    for (u32 i = 0; i < VR_STATIONS; ++i) {
        const u8 *label = whole.panel + LABELS + LABEL_STEP * i;
        to->labels[i] = (signed char)(load16(label + 4) ? load16(label + STATE) : -1);
    }
}

int pe32_panel_get(struct pe32_panel_view *view)
{
    if (!whole.fresh) return 0;
    view->width = whole.width;
    view->height = whole.height;
    view->top = whole.top;
    view->down = whole.down;
    view->glass = whole.glass;
    view->needle_count = needles.hidden > 0 ? needles.count : 0;
    view->needles = needles.list;
    for (u32 i = 0; i < VR_SWITCHES; ++i) {
        const u8 *lamp = whole.panel + (i < sizeof SWITCHES / 2 ? SWITCHES[i] : 0);
        view->switches[i] = (short)(load(lamp) == (u32)whole.image + LAMP_CLASS ?
                                    load16(lamp + STATE) : -1);
    }
    get_lamps(&view->lamps);
    copy((u8 *)view->contacts, (const u8 *)whole.contacts, sizeof view->contacts);
    view->horizon[HORIZON_KNOWN] = load(whole.panel + BALL + BALL_ART) != 0;
    view->horizon[HORIZON_PITCH] = (short)load16(whole.panel + BALL + BALL_PITCH);
    view->horizon[HORIZON_ROLL] = (short)load16(whole.panel + BALL + BALL_ROLL);
    view->horizon[HORIZON_COMPASS] = (short)-whole.heading;
    view->horizon[HORIZON_RIGHT] = whole.force[0];
    view->horizon[HORIZON_UP] = whole.force[1];
    int height = (int)load(whole.aircraft + HEIGHT) % 1000000;
    view->drums[DRUM_ALTITUDE] = height < 0 ? height + 1000000 : height;
    view->drums[DRUM_FUEL] = needles.fuel;
    for (u32 i = 0; i < VR_CONTROLS; ++i)
        view->controls[i] = i < sizeof HELD / 2 ? (signed char)whole.aircraft[HELD[i]] : 0;
    for (u32 i = 0; i < sizeof COUNTS / 2; ++i) {
        const u8 *at = whole.aircraft + COUNTS[i];
        view->drums[DRUM_ROUNDS + i] = COUNTS[i] == 0x232 ? (signed char)*at : load16(at);
    }
    for (int i = 0; i < needles.count; ++i)
        needles.list[i].length = (short)(load16(needles.objects[i] + SHOWN) ?
                                         load16(needles.objects[i] + LENGTH) : 0);
    return 1;
}

int pe32_panel_has_marks(const u8 *mask, u32 width, u32 height, u32 margin)
{
    for (u32 y = 0; y < height; ++y) {
        const u8 *shown = mask + y * width, *kinds = whole.mask + ((u32)whole.top + y) * (width - 2 * margin);
        /* The art goes a little beyond the outline of the panel. */
        for (u32 x = 0; x < width; ++x)
            if (shown[x] == LIVE_OVERLAY &&
                (x < margin || x >= width - margin || kinds[x - margin] != LIVE_PANEL)) return 1;
    }
    return 0;
}

u32 pe32_panel_merge(const u8 *pixels, u32 pitch, const u8 *mask, u32 width, u32 height,
                     u32 margin, u8 *to, u8 *kind)
{
    u32 art = width - 2 * margin, size = art * (u32)whole.height;
    if (!whole.fresh || (u32)whole.width != art ||
        (u32)whole.top + height > (u32)whole.height) return 0;
    copy(to, whole.pixels, size);
    copy(kind, whole.mask, size);
    for (u32 y = 0; y < height; ++y) {
        u8 *row = to + ((u32)whole.top + y) * art, *kinds = kind + ((u32)whole.top + y) * art;
        const u8 *from = pixels + y * pitch + margin, *shown = mask + y * width + margin;
        /* What the game shows is always right, except for the outline of the
         * panel: that is a polygon, and it shakes. The lower view has no
         * glass. */
        for (u32 x = 0; x < art; ++x) {
            if (shown[x] == LIVE_WORLD || (shown[x] == LIVE_PANEL) != (kinds[x] == LIVE_PANEL)) continue;
            row[x] = from[x];
            kinds[x] = shown[x];
        }
    }
    return (u32)whole.height;
}
