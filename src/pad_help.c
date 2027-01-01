/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "pad_help.h"

#include "font.h"
#include "gamepad_map.h"

#include <math.h>

const struct pad_labels pad_labels_xbox = {{'A', 'B', 'X', 'Y'}, "LB", "RB", "LT", "RT", "Back"};
const struct pad_labels pad_labels_sony = {{'x', 'o', 's', 't'}, "L1", "R1", "L2", "R2", "Share"};
const struct pad_labels pad_labels_nintendo = {{'B', 'A', 'Y', 'X'}, "L", "R", "ZL", "ZR", "-"};

enum {
    WIDE = MENU_WIDTH * MENU_SCALE, HIGH = MENU_HEIGHT * MENU_SCALE,
    ROW = 14, PANEL = 122, EDGE = 4, MAX_ROWS = 12
};

/* 0xAABBGGRR */
static const uint32_t panel_color = 0xc8202818, text_color = 0xffe4f0e8, caption_color = 0xff70e0ff,
                      dark = 0xff181c18, dim = 0xff686c68, light = 0xffd8dcd8, white = 0xffffffff;

/* ---- Shapes with smooth edges, in units of the menu -------------------------- */

static float box_distance(float x, float y, float half_w, float half_h, float round)
{
    float dx = fabsf(x) - half_w + round, dy = fabsf(y) - half_h + round;
    return hypotf(fmaxf(dx, 0), fmaxf(dy, 0)) + fminf(fmaxf(dx, dy), 0) - round;
}

/* To a triangle around the centre that points up. */
static float triangle_distance(float x, float y, float size)
{
    return fmaxf(y - size * 0.5f, fabsf(x) * 0.866f - y * 0.5f - size * 0.5f);
}

static float cross_distance(float x, float y, float size)
{
    float a = (x + y) * 0.7071f, b = (x - y) * 0.7071f;
    return fminf(box_distance(a, b, size, 0, 0), box_distance(a, b, 0, size, 0));
}

enum shape { BOX, TRIANGLE, CROSS };

/* LINE is the width of the outline, or 0 for a filled shape. TURN is a number
 * of quarters, clockwise. */
static void draw(uint32_t *pixels, enum shape shape, float cx, float cy, float w, float h,
                 float round, int turn, float line, uint32_t color)
{
    float reach = fmaxf(w, h) + line + 1;
    int x0 = (int)fmaxf((cx - reach) * MENU_SCALE, 0), y0 = (int)fmaxf((cy - reach) * MENU_SCALE, 0);
    int x1 = (int)fminf((cx + reach) * MENU_SCALE, WIDE), y1 = (int)fminf((cy + reach) * MENU_SCALE, HIGH);
    for (int j = y0; j < y1; ++j) {
        for (int i = x0; i < x1; ++i) {
            float x = ((float)i + 0.5f) / MENU_SCALE - cx, y = ((float)j + 0.5f) / MENU_SCALE - cy;
            for (int k = 0; k < turn; ++k) {
                float old = x;
                x = y;
                y = -old;
            }
            float d = shape == BOX ? box_distance(x, y, w, h, round)
                    : shape == TRIANGLE ? triangle_distance(x, y, w) : cross_distance(x, y, w);
            if (line > 0) d = fabsf(d) - line / 2;
            float cover = fminf(fmaxf(0.5f - d * MENU_SCALE, 0), 1) * (float)(color >> 24) / 255;
            if (cover <= 0) continue;
            uint32_t *p = pixels + j * WIDE + i, out = 0;
            for (int shift = 0; shift < 32; shift += 8) {
                float part = shift == 24 ? 255 : (float)(color >> shift & 0xff);
                float under = (float)(*p >> shift & 0xff);
                out |= (uint32_t)(part * cover + under * (1 - cover) + 0.5f) << shift;
            }
            *p = out;
        }
    }
}

static void disc(uint32_t *pixels, float x, float y, float r, uint32_t color)
{
    draw(pixels, BOX, x, y, r, r, r, 0, 0, color);
}

static void print(uint32_t *pixels, float x, float y, float size, enum font_face face,
                  const char *text, uint32_t color)
{
    font_print(pixels, WIDE, HIGH, x * MENU_SCALE, y * MENU_SCALE, size * MENU_SCALE, face, text,
               color);
}

static void print_centred(uint32_t *pixels, float x, float y, float size, const char *text,
                          uint32_t color)
{
    print(pixels, x - font_width(FONT_BOLD, size, text) / 2, y, size, FONT_BOLD, text, color);
}

/* ---- Buttons ----------------------------------------------------------------- */

static void pill(uint32_t *pixels, float x, float y, const char *text, bool lit)
{
    float half = fmaxf(font_width(FONT_BOLD, 7.5f, text) / 2 + 3, 8);
    draw(pixels, BOX, x, y, half, 5, 2.5f, 0, 0, lit ? caption_color : light);
    print_centred(pixels, x, y, 7.5f, text, dark);
}

static void face_button(uint32_t *pixels, float x, float y, char label)
{
    static const struct { char label; uint32_t color; } colors[] = {
        {'A', 0xff50b060}, {'B', 0xff4048d8}, {'X', 0xffe08840}, {'Y', 0xff30b8e8},
        {'x', 0xfff0b090}, {'o', 0xff7070f0}, {'s', 0xffd090e0}, {'t', 0xffa0d070},
    };
    uint32_t color = light;
    for (size_t i = 0; i < sizeof colors / sizeof *colors; ++i)
        if (colors[i].label == label) color = colors[i].color;
    if (label >= 'A' && label <= 'Z') {
        disc(pixels, x, y, 5.5f, color);
        print_centred(pixels, x, y, 8.5f, (char[]){label, 0}, label == 'Y' ? dark : white);
        return;
    }
    disc(pixels, x, y, 5.5f, dark);
    if (label == 'x') draw(pixels, CROSS, x, y, 3, 3, 0, 0, 1, color);
    if (label == 'o') draw(pixels, BOX, x, y, 2.7f, 2.7f, 2.7f, 0, 1, color);
    if (label == 's') draw(pixels, BOX, x, y, 2.4f, 2.4f, 0, 0, 1, color);
    if (label == 't') draw(pixels, TRIANGLE, x, y + 0.5f, 3, 3, 0, 0, 1, color);
}

/* Quarters clockwise from up. */
static void offset(int turn, float by, float *x, float *y)
{
    if (turn == 0) *y -= by;
    if (turn == 1) *x += by;
    if (turn == 2) *y += by;
    if (turn == 3) *x -= by;
}

static void pad_direction(uint32_t *pixels, float x, float y, int turn)
{
    draw(pixels, BOX, x, y, 5.5f, 2, 0.7f, 0, 0, dim);
    draw(pixels, BOX, x, y, 2, 5.5f, 0.7f, 0, 0, dim);
    offset(turn, 3.6f, &x, &y);
    draw(pixels, BOX, x, y, 2, 2, 0.7f, 0, 0, white);
}

static void stick_direction(uint32_t *pixels, float x, float y, int turn)
{
    disc(pixels, x, y, 3.6f, dim);
    print_centred(pixels, x, y, 5.5f, "R", white);
    offset(turn, 5.2f, &x, &y);
    draw(pixels, TRIANGLE, x, y, 1.8f, 1.8f, 0, turn, 0, white);
}

static void stick_click(uint32_t *pixels, float x, float y, const char *side)
{
    draw(pixels, BOX, x, y, 5.5f, 5.5f, 5.5f, 0, 0.8f, light);
    disc(pixels, x, y, 4, light);
    print_centred(pixels, x, y, 6, side, dark);
}

static void button_picture(uint32_t *pixels, float x, float y, int button, bool lit,
                           const struct pad_labels *labels)
{
    switch (button) {
    case GP_A: case GP_B: case GP_X: case GP_Y:
        face_button(pixels, x, y, labels->face[button - GP_A]); break;
    case GP_LB: pill(pixels, x, y, labels->lb, lit); break;
    case GP_RB: pill(pixels, x, y, labels->rb, lit); break;
    case GP_LT: pill(pixels, x, y, labels->lt, false); break;
    case GP_RT: pill(pixels, x, y, labels->rt, false); break;
    case GP_BACK: pill(pixels, x, y, labels->back, false); break;
    case GP_LSTICK: stick_click(pixels, x, y, "L"); break;
    case GP_RSTICK: stick_click(pixels, x, y, "R"); break;
    case GP_DUP: pad_direction(pixels, x, y, 0); break;
    case GP_DRIGHT: pad_direction(pixels, x, y, 1); break;
    case GP_DDOWN: pad_direction(pixels, x, y, 2); break;
    case GP_DLEFT: pad_direction(pixels, x, y, 3); break;
    case GP_SUP: stick_direction(pixels, x, y, 0); break;
    case GP_SRIGHT: stick_direction(pixels, x, y, 1); break;
    case GP_SDOWN: stick_direction(pixels, x, y, 2); break;
    case GP_SLEFT: stick_direction(pixels, x, y, 3); break;
    default: break;
    }
}

void pad_help_draw(uint32_t pixels[MENU_WIDTH * MENU_HEIGHT * MENU_SCALE * MENU_SCALE],
                   bool lb, bool rb, const struct pad_labels *labels)
{
    static const signed char sides[2][MAX_ROWS] = {
        {GP_LB, GP_LT, GP_LSTICK, GP_DUP, GP_DDOWN, GP_DLEFT, GP_DRIGHT, GP_BACK, -1},
        {GP_RB, GP_RT, GP_Y, GP_X, GP_B, GP_A, GP_SUP, GP_SDOWN, GP_SLEFT, GP_SRIGHT, GP_RSTICK, -1},
    };
    for (int side = 0; side < 2; ++side) {
        int shown[MAX_ROWS], rows = 0;
        for (const signed char *b = sides[side]; *b >= 0; ++b)
            if (*b == GP_LB || *b == GP_RB || *menu_action_of(*b, lb, rb)) shown[rows++] = *b;
        float left = side ? MENU_WIDTH - EDGE - PANEL : EDGE;
        float half = (float)(rows * ROW + 6) / 2, middle = MENU_HEIGHT - EDGE - half;
        draw(pixels, BOX, left + PANEL / 2.0f, middle, PANEL / 2.0f, half, 4, 0, 0, panel_color);
        for (int i = 0; i < rows; ++i) {
            float y = middle - half + 3 + ((float)i + 0.5f) * ROW;
            bool held = shown[i] == GP_LB ? lb : shown[i] == GP_RB && rb;
            bool shoulder = shown[i] == GP_LB || shown[i] == GP_RB;
            const char *text = !shoulder ? menu_action_of(shown[i], lb, rb)
                             : !held ? "tap: next view" : lb && rb ? "held"
                             : lb ? "aircraft and HUD" : "weapons, views";
            button_picture(pixels, left + 17, y, shown[i], held, labels);
            print(pixels, left + 35, y, 10, FONT_PLAIN, text, held ? caption_color : text_color);
        }
    }
}
