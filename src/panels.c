/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "panels.h"

#include "font.h"
#include "gamepad_map.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

const struct pad_labels pad_labels_xbox = {{'A', 'B', 'X', 'Y'}, "LB", "RB", "LT", "RT", "Back"};
const struct pad_labels pad_labels_sony = {{'x', 'o', 's', 't'}, "L1", "R1", "L2", "R2", "Share"};
const struct pad_labels pad_labels_nintendo = {{'B', 'A', 'Y', 'X'}, "L", "R", "ZL", "ZR", "-"};

enum { ROW = 14, MAX_ROWS = 12, TITLE = 24, STICK = GP_BUTTON_COUNT /* in all directions */ };

/* A picture, in pixels. */
struct canvas {
    uint32_t *pixels;
    int wide, high;
};

/* 0xAABBGGRR */
static const uint32_t panel_color = 0xf0202818, held_color = 0xc8202818, title_color = 0xff2c5c34,
                      text_color = 0xffe4f0e8, caption_color = 0xff70e0ff, name_color = 0xffa8c0ac,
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
static void draw(struct canvas c, enum shape shape, float cx, float cy, float w, float h,
                 float round, int turn, float line, uint32_t color)
{
    float reach = fmaxf(w, h) + line + 1;
    int x0 = (int)fmaxf((cx - reach) * MENU_SCALE, 0), y0 = (int)fmaxf((cy - reach) * MENU_SCALE, 0);
    int x1 = (int)fminf((cx + reach) * MENU_SCALE, (float)c.wide), y1 = (int)fminf((cy + reach) * MENU_SCALE, (float)c.high);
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
            uint32_t *p = c.pixels + j * c.wide + i, out = 0;
            for (int shift = 0; shift < 32; shift += 8) {
                float part = shift == 24 ? 255 : (float)(color >> shift & 0xff);
                float under = (float)(*p >> shift & 0xff);
                out |= (uint32_t)(part * cover + under * (1 - cover) + 0.5f) << shift;
            }
            *p = out;
        }
    }
}

static void fill(struct canvas c, float x, float y, float w, float h, uint32_t color)
{
    draw(c, BOX, x + w / 2, y + h / 2, w / 2, h / 2, 0, 0, 0, color);
}

static void disc(struct canvas c, float x, float y, float r, uint32_t color)
{
    draw(c, BOX, x, y, r, r, r, 0, 0, color);
}

static void print(struct canvas c, float x, float y, float size, enum font_face face,
                  const char *text, uint32_t color)
{
    font_print(c.pixels, c.wide, c.high, x * MENU_SCALE, y * MENU_SCALE, size * MENU_SCALE, face, text,
               color);
}

static void print_centred(struct canvas c, float x, float y, float size, const char *text,
                          uint32_t color)
{
    print(c, x - font_width(FONT_BOLD, size, text) / 2, y, size, FONT_BOLD, text, color);
}

/* ---- Buttons ----------------------------------------------------------------- */

static float pill_half(const char *text)
{
    return fmaxf(font_width(FONT_BOLD, 7.5f, text) / 2 + 3, 6);
}

static void pill(struct canvas c, float x, float y, const char *text, bool lit)
{
    float half = pill_half(text);
    draw(c, BOX, x, y, half, 5, 2.5f, 0, 0, lit ? caption_color : light);
    print_centred(c, x, y, 7.5f, text, dark);
}

static void face_button(struct canvas c, float x, float y, char label)
{
    static const struct { char label; uint32_t color; } colors[] = {
        {'A', 0xff50b060}, {'B', 0xff4048d8}, {'X', 0xffe08840}, {'Y', 0xff30b8e8},
        {'x', 0xfff0b090}, {'o', 0xff7070f0}, {'s', 0xffd090e0}, {'t', 0xffa0d070},
    };
    uint32_t color = light;
    for (size_t i = 0; i < sizeof colors / sizeof *colors; ++i)
        if (colors[i].label == label) color = colors[i].color;
    if (label >= 'A' && label <= 'Z') {
        disc(c, x, y, 5.5f, color);
        print_centred(c, x, y, 8.5f, (char[]){label, 0}, label == 'Y' ? dark : white);
        return;
    }
    disc(c, x, y, 5.5f, dark);
    if (label == 'x') draw(c, CROSS, x, y, 3, 3, 0, 0, 1, color);
    if (label == 'o') draw(c, BOX, x, y, 2.7f, 2.7f, 2.7f, 0, 1, color);
    if (label == 's') draw(c, BOX, x, y, 2.4f, 2.4f, 0, 0, 1, color);
    if (label == 't') draw(c, TRIANGLE, x, y + 0.5f, 3, 3, 0, 0, 1, color);
}

/* Quarters clockwise from up. */
static void offset(int turn, float by, float *x, float *y)
{
    if (turn == 0) *y -= by;
    if (turn == 1) *x += by;
    if (turn == 2) *y += by;
    if (turn == 3) *x -= by;
}

static void pad_direction(struct canvas c, float x, float y, int turn)
{
    draw(c, BOX, x, y, 5.5f, 2, 0.7f, 0, 0, dim);
    draw(c, BOX, x, y, 2, 5.5f, 0.7f, 0, 0, dim);
    offset(turn, 3.6f, &x, &y);
    draw(c, BOX, x, y, 2, 2, 0.7f, 0, 0, white);
}

static void stick_direction(struct canvas c, float x, float y, int turn)
{
    disc(c, x, y, 3.6f, dim);
    print_centred(c, x, y, 5.5f, "R", white);
    offset(turn, 5.2f, &x, &y);
    draw(c, TRIANGLE, x, y, 1.8f, 1.8f, 0, turn, 0, white);
}

static void stick_click(struct canvas c, float x, float y, const char *side)
{
    draw(c, BOX, x, y, 5.5f, 5.5f, 5.5f, 0, 0.8f, light);
    disc(c, x, y, 4, light);
    print_centred(c, x, y, 6, side, dark);
}

static void button_picture(struct canvas c, float x, float y, int button, bool lit,
                           const struct pad_labels *labels)
{
    switch (button) {
    case GP_A: case GP_B: case GP_X: case GP_Y:
        face_button(c, x, y, labels->face[button - GP_A]); break;
    case GP_LB: pill(c, x, y, labels->lb, lit); break;
    case GP_RB: pill(c, x, y, labels->rb, lit); break;
    case GP_LT: pill(c, x, y, labels->lt, false); break;
    case GP_RT: pill(c, x, y, labels->rt, false); break;
    case GP_BACK: pill(c, x, y, labels->back, false); break;
    case GP_LSTICK: stick_click(c, x, y, "L"); break;
    case GP_RSTICK: stick_click(c, x, y, "R"); break;
    case GP_DUP: pad_direction(c, x, y, 0); break;
    case GP_DRIGHT: pad_direction(c, x, y, 1); break;
    case GP_DDOWN: pad_direction(c, x, y, 2); break;
    case GP_DLEFT: pad_direction(c, x, y, 3); break;
    case STICK:
        for (int turn = 0; turn < 4; ++turn) stick_direction(c, x, y, turn);
        break;
    case GP_SUP: stick_direction(c, x, y, 0); break;
    case GP_SRIGHT: stick_direction(c, x, y, 1); break;
    case GP_SDOWN: stick_direction(c, x, y, 2); break;
    case GP_SLEFT: stick_direction(c, x, y, 3); break;
    default: break;
    }
}

/* Half the width of the picture. */
static float button_half(int button, const struct pad_labels *labels)
{
    const char *text = button == GP_LB ? labels->lb : button == GP_RB ? labels->rb
                     : button == GP_LT ? labels->lt : button == GP_RT ? labels->rt
                     : button == GP_BACK ? labels->back : NULL;
    return text ? pill_half(text) : button >= GP_SUP && button <= STICK ? 7 : 5.5f;
}

void panel_draw_held(int side, uint32_t *pixels, bool lb, bool rb, const struct pad_labels *labels)
{
    static const signed char sides[2][MAX_ROWS] = {
        {GP_LB, GP_LT, GP_LSTICK, GP_DUP, GP_DDOWN, GP_DLEFT, GP_DRIGHT, GP_BACK, -1},
        {GP_RB, GP_RT, GP_Y, GP_X, GP_B, GP_A, GP_SUP, GP_SDOWN, GP_SLEFT, GP_SRIGHT, GP_RSTICK, -1},
    };
    struct canvas c = {pixels, MENU_SIDE_WIDTH * MENU_SCALE, MENU_HEIGHT * MENU_SCALE};
    int shown[MAX_ROWS], rows = 0;
    memset(pixels, 0, (size_t)c.wide * (size_t)c.high * sizeof *pixels);
    for (const signed char *b = sides[side]; *b >= 0; ++b)
        if (*b == GP_LB || *b == GP_RB || *menu_action_of(*b, lb, rb)) shown[rows++] = *b;
    float left = side ? 0 : MENU_SIDE_WIDTH - HELD_WIDTH, height = (float)(rows * ROW + 6);
    fill(c, left, MENU_HEIGHT - height, HELD_WIDTH, height, held_color);
    for (int i = 0; i < rows; ++i) {
        float y = MENU_HEIGHT - height + 3 + ((float)i + 0.5f) * ROW;
        bool held = shown[i] == GP_LB ? lb : shown[i] == GP_RB && rb;
        bool shoulder = shown[i] == GP_LB || shown[i] == GP_RB;
        const char *text = !shoulder ? menu_action_of(shown[i], lb, rb)
                         : !held ? "tap: next view" : lb && rb ? "held"
                         : lb ? "aircraft and HUD" : "weapons, views";
        button_picture(c, left + 17, y, shown[i], held, labels);
        print(c, left + 35, y, 10, FONT_PLAIN, text, held ? caption_color : text_color);
    }
}

/* ---- Around the menu ----------------------------------------------------------- */

/* After the game's manual, GAME.HLP. A # begins a heading. In braces are buttons
 * of the gamepad, and after the bar the key for who has none. */
static const char *const how_to_play[] = {
    "#Take off",
    "{SU|+} throttle up, {DU|0} switches the HUD on",
    "At 150 knots pull up, then {DD|G} gear up",
    "{LB A|A} the autopilot keeps the aircraft level",
    "#Attack",
    "{Y|M} master arm, {RB DR|F1-F11} weapon station",
    "{DU|0} HUD mode: NAV, PAVE, CCIP",
    "{RT|Num 0} cannon: aim with the cross, short bursts",
    "Sidewinder: {A|Return} at the highest tone",
    "Maverick: {LB RB DR|Num +} TV, {RB S|Arrows} aim, {A|Return} fire",
    "PAVE: {X|Tab} picks a diamond, {A|Return} when it is thick",
    "HARM: {RB DU|H} picks a radar, fly at it, {A|Return} fire",
    "Bombs, CCIP: {A|Return} marks what is under the cross,",
    "fly level over it and they drop by themselves",
    "#Under fire",
    "Turn across the path of the missile and drop",
    "{RB B|;} chaff for radar, {RB X|'} flares for heat seekers",
    "#On the way",
    "{RB DD|W} next waypoint, {LB X|T} TACAN points to it.",
    "With {LB A|A} the autopilot on, too, it flies there",
    "#Land",
    "{DD|G} gear below 200 knots, {DL|F} flaps, {LT|Space} brakes",
    "Missions 1 to 4 are training",
};

static int button_named(const char *name, size_t n)
{
    static const struct { const char *name; int button; } names[] = {
        {"A", GP_A}, {"B", GP_B}, {"X", GP_X}, {"Y", GP_Y}, {"LB", GP_LB}, {"RB", GP_RB},
        {"LT", GP_LT}, {"RT", GP_RT}, {"DU", GP_DUP}, {"DD", GP_DDOWN}, {"DL", GP_DLEFT},
        {"DR", GP_DRIGHT}, {"SU", GP_SUP}, {"S", STICK},
    };
    for (size_t i = 0; i < sizeof names / sizeof *names; ++i)
        if (strlen(names[i].name) == n && !strncmp(names[i].name, name, n)) return names[i].button;
    return -1;
}

/* Text with buttons or keys in braces. */
static void print_marked(struct canvas c, float x, float y, float size, const char *text,
                         const struct pad_labels *labels, bool gamepad)
{
    char part[96];
    while (*text) {
        size_t n = strcspn(text, "{");
        snprintf(part, sizeof part, "%.*s", (int)n, text);
        print(c, x, y, size, FONT_PLAIN, part, text_color);
        x += font_width(FONT_PLAIN, size, part);
        text += n;
        if (!*text) return;
        const char *bar = strchr(text, '|'), *end = strchr(bar, '}');
        if (gamepad) {
            for (const char *b = text + 1; b < bar; b += n + (b[n] == ' ')) {
                n = strcspn(b, " |");
                int button = button_named(b, n);
                float half = button_half(button, labels);
                button_picture(c, x + half, y, button, false, labels);
                x += 2 * half + 1;
            }
        } else {
            snprintf(part, sizeof part, "%.*s", (int)(end - bar - 1), bar + 1);
            pill(c, x + pill_half(part), y, part, false);
            x += 2 * pill_half(part) + 1;
        }
        text = end + 1;
    }
}

static void draw_how_to_play(struct canvas c, const struct pad_labels *labels, bool gamepad)
{
    float y = TITLE + 10;
    for (size_t i = 0; i < sizeof how_to_play / sizeof *how_to_play; ++i) {
        const char *line = how_to_play[i];
        if (*line == '#') {
            if (i) y += 4;
            print(c, 8, y, 10, FONT_BOLD, line + 1, caption_color);
        } else {
            print_marked(c, 8, y, 9, line, labels, gamepad);
        }
        y += 13.2f;
    }
}

static void draw_gamepad(struct canvas c, const struct pad_labels *labels)
{
    static const int rows[] = {
        GP_A, GP_B, GP_X, GP_Y, GP_LT, GP_RT, GP_DUP, GP_DDOWN, GP_DLEFT, GP_DRIGHT,
        GP_SUP, GP_SDOWN, GP_SLEFT, GP_SRIGHT, GP_LSTICK, GP_RSTICK, GP_BACK,
    };
    static const float columns[] = {32, 101, 170};
    static const float size = 9;
    float y = TITLE + 12;
    print(c, columns[0], y, size, FONT_PLAIN, "alone", name_color);
    button_picture(c, columns[1] + 8, y, GP_LB, false, labels);
    button_picture(c, columns[2] + 8, y, GP_RB, false, labels);
    for (size_t i = 0; i < sizeof rows / sizeof *rows; ++i) {
        y += 15.2f;
        button_picture(c, 16, y, rows[i], false, labels);
        for (int k = 0; k < 3; ++k)
            print(c, columns[k], y, size, FONT_PLAIN, menu_action_of(rows[i], k == 1, k == 2), text_color);
    }
    y += 18;
    print_marked(c, 8, y, size, "{LB RB|} held: {Y|} jettison all", labels, true);
    button_picture(c, 142 + pill_half(labels->back), y, GP_BACK, false, labels);
    print(c, 145 + 2 * pill_half(labels->back), y, size, FONT_PLAIN, "eject", text_color);
    print_marked(c, 8, y += 15, size, "Hold {RB|} and tap {LB|} for the next view", labels, true);
    print(c, 8, y + 15, size, FONT_PLAIN, "Left stick: pitch and roll   Start: this menu", text_color);
}

static void draw_keyboard(struct canvas c)
{
    enum { ROWS = 9 };
    const char *line;
    for (int i = 0; (line = menu_keyboard_line(i)); ++i) {
        float x = 10 + (float)(i / ROWS) * 154, y = TITLE + 9 + (float)(i % ROWS) * 11.2f;
        size_t n = strcspn(line, "\t");
        char key[32];
        snprintf(key, sizeof key, "%.*s", (int)n, line);
        print(c, x, y, 9, FONT_PLAIN, key, name_color);
        if (line[n]) print(c, x + 58, y, 9, FONT_PLAIN, line + n + 1, text_color);
    }
}

void panel_draw(enum panel panel, uint32_t *pixels, const struct pad_labels *labels, bool gamepad)
{
    static const char *const titles[] = {"How to play", "Gamepad", "Keyboard and mouse"};
    int w = panel == PANEL_BOTTOM ? MENU_WIDTH : MENU_SIDE_WIDTH;
    int h = panel == PANEL_BOTTOM ? PANEL_BOTTOM_HEIGHT : MENU_HEIGHT;
    struct canvas c = {pixels, w * MENU_SCALE, h * MENU_SCALE};
    memset(pixels, 0, (size_t)c.wide * (size_t)c.high * sizeof *pixels);
    fill(c, 0, 0, (float)w, (float)h, panel_color);
    fill(c, 0, 0, (float)w, TITLE - 2, title_color);
    print(c, 8, TITLE / 2.0f - 1, 12, FONT_BOLD, titles[panel], white);
    if (panel == PANEL_LEFT) draw_how_to_play(c, labels, gamepad);
    if (panel == PANEL_RIGHT) draw_gamepad(c, labels);
    if (panel == PANEL_BOTTOM) draw_keyboard(c);
}
