/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "pe32_hud.h"
#include "scene_frame.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;

/* Addresses in A10Sim.dll (docs/renderer-vr.md). */
enum { HUD = 0xb1974, HUD_PITCH = 0xb1970, HUD_PIXELS = 0xb1984, HUD_HEIGHT = 0xb1994,
       HUD_WIDTH = 0xb1996, HUD_SIZE = 0xb1978, LADDER_SCALES = 0xa50c8 };
/* Its parts: a list that depends on the mode, and tapes or numbers instead. */
enum { PART_LIST = 0x8a, PART_COUNT = 0x152, PART_SLOTS = 0x158, SLOTS = 11, LIST_LIMIT = 50 };
enum { ENABLED = 4, SHOWN = 6, DRAW = 0x10 /* method */,
       PART_BYTES = 0x124 };
/* Of the ladder (FUN_10016460). Its points are pairs in 2^14ths of a pixel. */
enum { LADDER_PITCH = 0x14, LADDER_ROLL = 0x18, LADDER_X = 0x48, LADDER_Y = 0x4a, LADDER_POINTS = 0x52,
       LADDER_NUMBERS = 9 /* the first of two */ };
/* Classes of parts. */
enum { SPEED_TAPE = 0x99d98, HEIGHT_TAPE = 0x99dc8, LADDER = 0x99f40, WAYPOINT = 0x99fa0,
       BOMB_SIGHT = 0x99fd8, TARGETS = 0x9a008, GUN_CROSS = 0x9a070, FLIGHT_PATH = 0x9a2d0 };

static struct {
    u8 *image;
    const u8 *pixels;
    s32 pitch;
    int on;                     /* in place of drawing */
    u32 moves;                  /* what is drawn has these flags */
    const u8 *part;
    u32 count, end, words[SCENE_HUD_WORDS];
} hud;

static u32 load(const u8 *at)
{
    return *(const u32 __attribute__((aligned(1), may_alias)) *)at;
}

static s32 load16(const u8 *at)
{
    return *(const int16_t __attribute__((aligned(1), may_alias)) *)at;
}

static void store(u8 *at, u32 value)
{
    *(u32 __attribute__((aligned(1), may_alias)) *)at = value;
}

static u32 pair(s32 low, s32 high)
{
    return (u16)low | (u32)high << 16;
}

static u32 *add(u32 kind, u32 more)
{
    if (hud.end + SCENE_MARK_WORDS + more > SCENE_HUD_WORDS) return 0;
    u32 *out = hud.words + hud.end;
    hud.end += SCENE_MARK_WORDS + more;
    ++hud.count;
    out[0] = kind | hud.moves;
    return out;
}

/* From an address to the pixel. It can be a little outside of the display. */
static void find_pixel(const u8 *at, s32 *x, s32 *y)
{
    enum { AROUND = 64 };
    s32 i = (s32)(at - hud.pixels) + AROUND * hud.pitch + AROUND;
    *x = i % hud.pitch - AROUND;
    *y = i / hud.pitch - AROUND;
}

/* In 16ths of a pixel, between the middles of the first and the last one. */
static void add_line(const u8 *start, u32 kind, s32 x0, s32 y0, s32 x1, s32 y1)
{
    /* It is not always the corner of the display. */
    s32 x, y;
    find_pixel(start, &x, &y);
    u32 *out = add(kind, 0);
    if (!out) return;
    out[1] = pair(x * 16 + x0, y * 16 + y0);
    out[2] = pair(x * 16 + x1, y * 16 + y1);
}

static void add_pixels(const u8 *start, s32 x0, s32 y0, s32 x1, s32 y1)
{
    add_line(start, SCENE_MARK_LINE, x0 * 16 + 8, y0 * 16 + 8, x1 * 16 + 8, y1 * 16 + 8);
}

/* The game rounds the place of a number on the ladder to whole pixels, which
 * shakes it against its line. What is missing, as in the size of a glyph. */
static u32 number_rest(s32 x, s32 y)
{
    enum { LEFT_OF = 8, ABOVE = 5 };
    const u8 *points = (const u8 *)load(hud.part + LADDER_POINTS);
    for (u32 i = LADDER_NUMBERS; i < LADDER_NUMBERS + 2; ++i) {
        s32 to_x = (s32)load(points + 8 * i) >> 10, to_y = (s32)load(points + 8 * i + 4) >> 10;
        if ((to_x >> 4) - LEFT_OF == x && (to_y >> 4) - ABOVE == y)
            return (u32)(to_x & 15) << 8 | (u32)(to_y & 15) << 12;
    }
    return 0;
}

static void add_glyph(const u8 *bits, const u8 *at, s32 stride, s32 bytes, s32 rows)
{
    if (bytes < 1 || bytes > SCENE_GLYPH_BYTES || rows < 1 || rows > SCENE_GLYPH_ROWS) return;
    s32 x, y;
    find_pixel(at, &x, &y);
    u32 *out = add(SCENE_MARK_GLYPH, (u32)(bytes * rows + 3) / 4);
    if (!out) return;
    out[1] = pair(x, y);
    out[2] = pair(bytes, rows) | (hud.moves & SCENE_MARK_ON_LADDER ? number_rest(x, y) : 0);
    u32 *pixels = out + SCENE_MARK_WORDS;
    for (u32 i = 0; i < (u32)(bytes * rows + 3) / 4; ++i) pixels[i] = 0;
    for (s32 row = 0; row < rows; ++row)
        for (s32 i = 0; i < bytes; ++i) {
            u32 n = (u32)(row * bytes + i);
            pixels[n / 4] |= (u32)bits[row * stride + i] << 8 * (n % 4);
        }
}

/* The game's functions. The first bytes of each move to a place of their own,
 * followed by a jump to the rest. */
enum { DRAW_GLYPH, DRAW_LINE, DRAW_FINE, DRAW_DASHED, DRAW_PIXEL, DRAW_COLUMN, DRAW_ROW, FUNCTIONS };
static u8 (*begins)[16];

static void glyph(const u8 *bits, const u8 *old, u8 *at, s32 pitch, s32 stride, s32 bytes,
                  s32 rows, u32 colour, s32 change)
{
    typedef void (*function)(const u8 *, const u8 *, u8 *, s32, s32, s32, s32, u32, s32);
    if (hud.on) add_glyph(bits, at, stride, bytes, (int16_t)rows);
    else ((function)(u32)begins[DRAW_GLYPH])(bits, old, at, pitch, stride, bytes, rows, colour, change);
}

typedef void (*line_function)(u8 *, s32, s32, s32, s32, s32, u32);

static void line(u8 *start, s32 pitch, s32 x0, s32 y0, s32 x1, s32 y1, u32 colour)
{
    if (hud.on) add_pixels(start, x0, y0, x1, y1);
    else ((line_function)(u32)begins[DRAW_LINE])(start, pitch, x0, y0, x1, y1, colour);
}

static void fine_line(u8 *start, s32 pitch, s32 x0, s32 y0, s32 x1, s32 y1, u32 colour)
{
    if (hud.on) add_line(start, SCENE_MARK_LINE, x0, y0, x1, y1);
    else ((line_function)(u32)begins[DRAW_FINE])(start, pitch, x0, y0, x1, y1, colour);
}

static void dashed_line(u8 *start, s32 pitch, s32 x0, s32 y0, s32 x1, s32 y1, u32 colour)
{
    if (hud.on) add_line(start, SCENE_MARK_DASHED, x0, y0, x1, y1);
    else ((line_function)(u32)begins[DRAW_DASHED])(start, pitch, x0, y0, x1, y1, colour);
}

static void pixel(u8 *start, s32 pitch, s32 x, s32 y, u32 colour)
{
    typedef void (*function)(u8 *, s32, s32, s32, u32);
    /* This is only for the tip of two lines, to have it once. */
    if (!hud.on) ((function)(u32)begins[DRAW_PIXEL])(start, pitch, x, y, colour);
}

static void column(u8 *start, s32 pitch, s32 x, s32 y0, s32 y1, u32 colour)
{
    typedef void (*function)(u8 *, s32, s32, s32, s32, u32);
    if (!hud.on) ((function)(u32)begins[DRAW_COLUMN])(start, pitch, x, y0, y1, colour);
    else if (y0 < y1) add_pixels(start, x, y0, x, y1 - 1);
    else if (y1 < y0) add_pixels(start, x, y1, x, y0 - 1);
}

static void row(u8 *start, s32 pitch, s32 x0, s32 x1, s32 y, u32 colour)
{
    typedef void (*function)(u8 *, s32, s32, s32, s32, u32);
    if (!hud.on) ((function)(u32)begins[DRAW_ROW])(start, pitch, x0, x1, y, colour);
    else if (x0 < x1) add_pixels(start, x0, y, x1 - 1, y);
    else if (x1 < x0) add_pixels(start, x1, y, x0 - 1, y);
}

int pe32_hud_install(u8 *image, u8 *code)
{
    /* Whole instructions of at least five bytes. */
    static const struct { u32 at, bytes; u8 code[8]; u32 hook; } functions[FUNCTIONS] = {
        {0x237c0, 8, {0x8b, 0x44, 0x24, 0x10, 0x8b, 0x4c, 0x24, 0x18}, (u32)glyph},
        {0x7a0a0, 7, {0x8b, 0x54, 0x24, 0x10, 0x83, 0xec, 0x10}, (u32)line},
        {0x7a1b0, 7, {0x8b, 0x44, 0x24, 0x14, 0x83, 0xec, 0x08}, (u32)fine_line},
        {0x7a540, 8, {0x8b, 0x44, 0x24, 0x14, 0x8b, 0x4c, 0x24, 0x0c}, (u32)dashed_line},
        {0x79d90, 8, {0x8b, 0x4c, 0x24, 0x10, 0x8b, 0x44, 0x24, 0x04}, (u32)pixel},
        {0x79fe0, 6, {0x53, 0x56, 0x8b, 0x74, 0x24, 0x18}, (u32)column},
        {0x7a040, 5, {0x8b, 0x54, 0x24, 0x0c, 0x53}, (u32)row},
    };
    for (u32 i = 0; i < FUNCTIONS; ++i)
        for (u32 k = 0; k < functions[i].bytes; ++k)
            if (image[functions[i].at + k] != functions[i].code[k]) return -1;
    begins = (u8 (*)[16])code;
    for (u32 i = 0; i < FUNCTIONS; ++i) {
        u8 *at = image + functions[i].at, *rest = begins[i] + functions[i].bytes;
        for (u32 k = 0; k < functions[i].bytes; ++k) begins[i][k] = at[k];
        rest[0] = 0xe9;
        store(rest + 1, (u32)(at + functions[i].bytes) - (u32)(rest + 5));
        at[0] = 0xe9;
        store(at + 1, functions[i].hook - (u32)(at + 5));
    }
    hud.image = image;
    return 0;
}

/* The tapes write their scales without a function: a long mark of 12 pixels
 * after four short ones of 6. */
static void add_scale(const u8 *part, int height)
{
    s32 top = load16(part + (height ? 0x20 : 0x1c)), until = load16(part + (height ? 0x22 : 0x20));
    s32 marks = load16(part + (height ? 0x24 : 0x22));
    s32 lengthy = load16(part + (height ? 0x2e : 0x28)), brief = load16(part + (height ? 0x2e : 0x26));
    for (s32 i = 0; i < marks; ++i, --until) {
        s32 y = top + 9 * i;
        if (until == 0) {
            add_pixels(hud.pixels, lengthy, y, lengthy + 11, y);
            until = 5;
        } else {
            add_pixels(hud.pixels, brief, y, brief + 5, y);
        }
    }
}

/* Most parts are smaller than the largest one, and one of them can be at the
 * end of the game's memory: how much of PART_BYTES there is. */
static u32 readable(const u8 *part)
{
    enum { PAGE = 4096, MINCORE = 218 };
    u32 left = PAGE - (u32)part % PAGE;
    u8 state;
    int result;
    if (left >= PART_BYTES) return PART_BYTES;
    __asm__ volatile("int $0x80" : "=a"(result) : "a"(MINCORE), "b"(part + left), "c"(PAGE), "d"(&state) : "memory");
    return result < 0 ? left : PART_BYTES;
}

/* Lines are 5 degrees apart. The game moves the first one by what is left of the
 * pitch, in whole pixels. Returns the 256ths of a pixel that this leaves out. */
static u32 ladder_rest(s32 pitch, s32 scale)
{
    enum { FIVE_DEGREES = 0x38e };
    s32 line = (pitch * 18 >> 14) + 1;
    return (u32)((int16_t)(pitch - line * FIVE_DEGREES) * scale) >> 8 & 0xff;
}

static void read_part(u8 *part)
{
    typedef void (__attribute__((fastcall)) *method)(u8 *);
    u8 saved[PART_BYTES];
    u32 class = load(part) - (u32)hud.image;
    const u32 size = readable(part);
    for (u32 i = 0; i < size; ++i) saved[i] = part[i];
    method draw = (method)load((const u8 *)load(part) + DRAW);
    hud.part = part;
    hud.moves = 0;
    if (class == LADDER) {
        s32 scale = load16(hud.image + LADDER_SCALES + 2 * load16(hud.image + HUD_SIZE));
        u32 *out = add(SCENE_MARK_LADDER, 0);
        if (out) {
            out[0] |= ladder_rest(load16(part + LADDER_PITCH), scale) << 8 | (u32)scale << 16;
            out[1] = pair(load16(part + LADDER_X), load16(part + LADDER_Y));
            out[2] = pair(load16(part + LADDER_PITCH), load16(part + LADDER_ROLL));
            hud.moves = SCENE_MARK_ON_LADDER;
        }
    } else if (class == WAYPOINT || class == BOMB_SIGHT || class == TARGETS || class == FLIGHT_PATH) {
        hud.moves = SCENE_MARK_MOVES | class << 16;
    }
    draw(part);
    if (class == SPEED_TAPE || class == HEIGHT_TAPE) add_scale(part, class == HEIGHT_TAPE);
    u32 all = hud.count, last = hud.end;
    draw(part);                 /* takes back the pixels without a function */
    hud.count = all;
    hud.end = last;
    for (u32 i = 0; i < size; ++i) part[i] = saved[i];
}

void pe32_hud_read(void)
{
    hud.count = hud.end = 0;
    if (!hud.image) return;
    u8 *display = (u8 *)load(hud.image + HUD);
    hud.pixels = (const u8 *)load(hud.image + HUD_PIXELS);
    hud.pitch = load16(hud.image + HUD_PITCH);
    if (!display || !hud.pixels || hud.pitch <= 0) return;
    u8 *parts[LIST_LIMIT + SLOTS];
    u32 count = 0, listed = (u32)load16(display + PART_COUNT);
    if (listed > LIST_LIMIT) return;
    for (u32 i = 0; i < listed + SLOTS; ++i) {
        u8 *part = (u8 *)load(display + (i < listed ? PART_LIST + 4 * i : PART_SLOTS + 4 * (i - listed)));
        if (!part) continue;
        /* The gun cross does not note whether it is shown. */
        int cross = load(part) - (u32)hud.image == GUN_CROSS;
        if (!load16(part + (cross ? ENABLED : SHOWN))) continue;
        u32 k = 0;
        while (k < count && parts[k] != part) ++k;
        if (k == count) parts[count++] = part;
    }
    hud.on = 1;
    for (u32 i = 0; i < count; ++i) read_part(parts[i]);
    hud.on = 0;
}

u32 pe32_hud_write(u32 *head, u32 *out, u32 room, const u8 *view, const u8 *pixmap)
{
    u32 end = hud.end;
    head[SCENE_MARKS] = 0;
    if (!hud.count || end > room) {
        hud.count = hud.end = 0;
        return 0;
    }
    s32 at = (s32)(hud.pixels - (const u8 *)load(pixmap + 8));
    head[SCENE_MARKS] = hud.count;
    head[SCENE_HUD_PLACE] = pair(at % hud.pitch - load16(pixmap + 0xc) / 2, at / hud.pitch);
    head[SCENE_HUD_SIZE] = pair(load16(hud.image + HUD_WIDTH), load16(hud.image + HUD_HEIGHT));
    head[SCENE_HUD_VIEW] = pair(load16(view + 0x3c), load16(view + 0x10));
    /* What the game's marks make of the glass. */
    head[SCENE_HUD_INK] = (1u | pixmap[0x92]) ^ 0xc0;
    for (u32 i = 0; i < end; ++i) out[i] = hud.words[i];
    hud.count = hud.end = 0;
    return end;
}
