/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "menu.h"

#include "font.h"
#include "gamepad_map.h"

#include <stdio.h>
#include <string.h>

enum {
    LINE = 16, LEFT = 40, WIDTH = MENU_WIDTH - 2 * LEFT, TITLE = 22, FIRST = 32,
    MAX_ITEMS = 12, TEXT_LINE = 13, TEXT_ROWS = 20, MAX_LINES = 40, LINE_CHARS = 64
};

/* 0xAABBGGRR */
static const uint32_t panel_color = 0xe0202818, title_color = 0xff2c5c34,
                      cursor_color = 0xff386c40, white = 0xffffffff, text_color = 0xffc8d8cc,
                      value_color = 0xffa8c0ac, hint_color = 0xff88a08c, bright_color = 0xff70e0ff;

struct item {
    char text[40], value[40];
    int page;               /* to open, or -1 */
    bool close, adjust;
    enum menu_action action;
    enum setting setting;
    int step, low, high;
};

struct page {
    const char *title;
    struct item items[MAX_ITEMS];
    int count;
    /* Pages of text have lines instead of items. */
    char lines[MAX_LINES][LINE_CHARS];
    int line_count;
};

static const char *const keyboard[] = {
    "Mouse       pitch and roll",
    "+  -        throttle",
    "Shift < >   rudder",
    "G           landing gear",
    "F  D        flaps down, up",
    "Space       brakes",
    "S           stability (SAS)",
    "A           autopilot",
    "M           master arm",
    "Tab         next target",
    "Return      lock or release",
    "Backspace   drop the lock",
    "Num 0       cannon",
    "F1-F11      weapon station",
    "F12         no station",
    "9  0        HUD mode",
    "E           ECM",
    ";  '        chaff, flare",
    "1 - 7       views",
    "Arrows      look around",
    "Ctrl        cockpit hand",
    "Esc         map",
    "",
    "Pause       this menu, also Alt+M",
    "Alt+Enter   full screen",
    "Ctrl+R      recenter the headset",
};

static const struct { unsigned char vk; const char *text; } actions[] = {
    {0x0d, "lock/release"}, {0x20, "brakes"}, {'G', "gear"}, {'M', "master arm"},
    {0x1b, "map (Esc)"}, {0x26, "look up"}, {0x28, "look down"}, {0x25, "look left"},
    {0x27, "look right"}, {0x09, "next target"}, {0x60, "cannon"}, {'F', "flaps down"},
    {'D', "flaps up"}, {'C', "gun rate"}, {'A', "autopilot"}, {'J', "jettison"},
    {'1', "cockpit"}, {'2', "instruments"}, {'3', "chase view"}, {'6', "tower view"},
    {0xde, "flare"}, {0xba, "chaff"}, {'S', "SAS"}, {'T', "TACAN"}, {'H', "RWR hand-off"},
    {'B', "altimeter"}, {0x08, "drop the lock"}, {'Z', "L fire ext."}, {'X', "R fire ext."},
    {0x7b, "no station"}, {'L', "lights"}, {'9', "HUD mode -"}, {'0', "HUD mode +"},
    {'E', "ECM"}, {0x70, "station 1"}, {0x71, "station 2"}, {0x72, "station 3"},
    {0x73, "station 4"}, {0x74, "station 5"}, {0x75, "station 6"}, {0x76, "station 7"},
    {0x77, "station 8"},
};

static const struct { int button; const char *name; } buttons[] = {
    {GP_A, "A"}, {GP_B, "B"}, {GP_X, "X"}, {GP_Y, "Y"}, {GP_RT, "RT"}, {GP_LT, "LT"},
    {GP_DUP, "Up"}, {GP_DDOWN, "Down"}, {GP_DLEFT, "Left"}, {GP_DRIGHT, "Right"},
    {GP_LSTICK, "L click"}, {GP_RSTICK, "R click"}, {GP_BACK, "Back"},
};

static const char *action_of(int button, int lb, int rb)
{
    unsigned vk = gamepad_vk(button, lb, rb);
    for (size_t i = 0; vk && i < sizeof actions / sizeof *actions; ++i)
        if (actions[i].vk == vk) return actions[i].text;
    return "";
}

static struct item *add(struct page *page, const char *text)
{
    struct item *item = &page->items[page->count++];
    *item = (struct item){.page = -1};
    snprintf(item->text, sizeof item->text, "%s", text);
    return item;
}

static void add_page(struct page *page, const char *text, enum menu_page target)
{
    add(page, text)->page = target;
}

static void add_action(struct page *page, const char *text, enum menu_action action)
{
    add(page, text)->action = action;
}

static struct item *add_setting(const struct menu *m, struct page *page, const char *text,
                                enum setting setting, int step, int low, int high,
                                const char *const *names)
{
    struct item *item = add(page, text);
    int value = m->settings->now[setting];
    item->adjust = true;
    item->action = MENU_CHANGED;
    item->setting = setting;
    item->step = step;
    item->low = low;
    item->high = high;
    if (names) snprintf(item->value, sizeof item->value, "%s", names[(value - low) / step]);
    else snprintf(item->value, sizeof item->value, "%d%%", value);
    return item;
}

static void add_line(struct page *page, const char *text)
{
    if (page->line_count < MAX_LINES)
        snprintf(page->lines[page->line_count++], LINE_CHARS, "%.63s", text);
}

static void make_page(const struct menu *m, enum menu_page which, struct page *page)
{
    static const char *const off_on[] = {"off", "on"};
    static const char *const views[] = {"original", "OpenGL"};
    static const char *const mirrors[] = {"cockpit", "left eye", "right eye", "both eyes"};
    static const char *const headsets[] = {"off", "on", "auto"};
    char line[128];
    memset(page, 0, sizeof *page);
    switch (which) {
    case PAGE_MAIN:
        page->title = "A-10 CUBA!";
        add(page, "Continue")->close = true;
        add_page(page, "Graphics...", PAGE_GRAPHICS);
        add_page(page, "Sound...", PAGE_SOUND);
        add_page(page, "Controls...", PAGE_CONTROLS);
        if (m->has_headset) add_page(page, "Headset...", PAGE_HEADSET);
        if (m->flying) add_action(page, "Restart the mission", MENU_RESTART);
        if (m->can_plan) add_action(page, "Edit flight paths", MENU_PLAN);
        if (m->can_start) add_action(page, "Choose another mission", MENU_START);
        add_action(page, "Quit", MENU_QUIT);
        break;
    case PAGE_GRAPHICS:
        page->title = "GRAPHICS";
        add_setting(m, page, "Full screen", SET_FULLSCREEN, 1, 0, 1, off_on);
        if (m->has_opengl)
            add_setting(m, page, "3D view", SET_POLYGONS, 1, 0, 1, views);
        else
            snprintf(add(page, "3D view")->value, 40, "original (no OpenGL 3.3)");
        add_setting(m, page, "Wait for the monitor (vsync)", SET_VSYNC, 1, 0, 1, off_on);
        break;
    case PAGE_SOUND:
        page->title = "SOUND";
        add_setting(m, page, "Volume", SET_VOLUME, 10, 0, 100, NULL);
        add_setting(m, page, "Mute", SET_MUTE, 1, 0, 1, off_on);
        break;
    case PAGE_CONTROLS:
        page->title = "CONTROLS";
        add_page(page, "Keyboard and mouse...", PAGE_KEYBOARD);
        add_page(page, "Gamepad...", PAGE_GAMEPAD);
        snprintf(add(page, "Connected gamepad")->value, 40, "%.39s",
                 m->gamepad[0] ? m->gamepad : "none");
        break;
    case PAGE_KEYBOARD:
        page->title = "KEYBOARD AND MOUSE";
        for (size_t i = 0; i < sizeof keyboard / sizeof *keyboard; ++i) add_line(page, keyboard[i]);
        break;
    case PAGE_GAMEPAD:
        page->title = "GAMEPAD";
        add_line(page, "        alone         with LB       with RB       with both");
        for (size_t i = 0; i < sizeof buttons / sizeof *buttons; ++i) {
            int b = buttons[i].button;
            snprintf(line, sizeof line, "%-8s%-14s%-14s%-14s%s", buttons[i].name,
                     action_of(b, 0, 0), action_of(b, 1, 0), action_of(b, 0, 1),
                     action_of(b, 1, 1));
            add_line(page, line);
        }
        add_line(page, "");
        add_line(page, "Left stick   pitch and roll");
        add_line(page, "Right stick  throttle and rudder");
        add_line(page, "R click      recenter while the headset is on");
        add_line(page, "Start        this menu");
        break;
    case PAGE_HEADSET: {
        page->title = "HEADSET";
        struct item *item = add(page, "VR Headset");
        item->adjust = true;
        item->action = MENU_HEADSET;
        snprintf(item->value, sizeof item->value, "%s", headsets[m->headset]);
        if (m->headset == HEADSET_OFF) break;
        add_setting(m, page, "Window shows", SET_VR_MIRROR, 1, 0, 3, mirrors);
        add_setting(m, page, "Size of maps and lists", SET_VR_SCREEN, 25, 50, 200, NULL);
        add_action(page, "Recenter (Ctrl+R)", MENU_RECENTER);
        break;
    }
    }
}

static void push(struct menu *m, enum menu_page page)
{
    if (m->depth == MENU_DEPTH) return;
    m->stack[m->depth].page = page;
    m->stack[m->depth++].at = 0;
}

void menu_open(struct menu *m)
{
    m->depth = m->confirm = 0;
    m->message[0] = 0;
    push(m, PAGE_MAIN);
}

/* What ends a flight has to be selected twice. */
static bool confirmed(struct menu *m, enum menu_action action)
{
    if (!m->flying || m->confirm == (int)action) return true;
    m->confirm = action;
    snprintf(m->message, sizeof m->message, "This ends the flight. Select again to do it.");
    return false;
}

enum menu_action menu_key(struct menu *m, enum menu_key key)
{
    struct page page;
    if (!m->depth) return MENU_NOTHING;
    int *at = &m->stack[m->depth - 1].at;
    make_page(m, m->stack[m->depth - 1].page, &page);
    if (key != MENU_SELECT) m->confirm = 0;
    m->message[0] = 0;
    if (key == MENU_BACK) {
        --m->depth;
        return MENU_NOTHING;
    }
    if (page.line_count) {
        int last = page.line_count > TEXT_ROWS ? page.line_count - TEXT_ROWS : 0;
        if (key == MENU_UP && *at > 0) --*at;
        if (key == MENU_DOWN && *at < last) ++*at;
        if (key == MENU_SELECT) --m->depth;
        return MENU_NOTHING;
    }
    if (key == MENU_UP || key == MENU_DOWN) {
        *at = (*at + (key == MENU_UP ? page.count - 1 : 1)) % page.count;
        return MENU_NOTHING;
    }
    const struct item *item = &page.items[*at];
    if (item->adjust) {
        int by = key == MENU_LEFT ? -1 : 1;
        if (item->action == MENU_HEADSET) {
            m->wanted = (enum headset)(((int)m->headset + by + 3) % 3);
            return MENU_HEADSET;
        }
        int value = m->settings->now[item->setting] / item->step * item->step + by * item->step;
        if (value > item->high) value = item->low;
        if (value < item->low) value = item->high;
        m->setting = item->setting;
        settings_set(m->settings, item->setting, value);
        return MENU_CHANGED;
    }
    if (key != MENU_SELECT) return MENU_NOTHING;
    if (item->close) m->depth = 0;
    if (item->page >= 0) push(m, (enum menu_page)item->page);
    if (item->action >= MENU_RESTART && !confirmed(m, item->action)) return MENU_NOTHING;
    return item->action;
}

static int page_height(const struct page *page)
{
    if (!page->line_count) return LINE * (page->count + 5);
    int rows = page->line_count < TEXT_ROWS ? page->line_count : TEXT_ROWS;
    return FIRST + TEXT_LINE * rows + 28;
}

bool menu_point(struct menu *m, int x, int y)
{
    struct page page;
    if (!m->depth) return false;
    make_page(m, m->stack[m->depth - 1].page, &page);
    int row = y - (MENU_HEIGHT - page_height(&page)) / 2 - FIRST + 2;
    if (page.line_count || row < 0 || row >= page.count * LINE || x < LEFT || x >= LEFT + WIDTH)
        return false;
    if (m->stack[m->depth - 1].at != row / LINE) m->confirm = 0;
    m->stack[m->depth - 1].at = row / LINE;
    return true;
}

static void fill(uint32_t *pixels, int stride, int x, int y, int width, int height, uint32_t color)
{
    uint32_t alpha = color >> 24, value = alpha << 24;
    for (int shift = 0; shift < 24; shift += 8)
        value |= ((color >> shift & 0xff) * alpha / 255) << shift;
    for (int j = y; j < y + height; ++j)
        for (int i = x; i < x + width; ++i) pixels[j * stride + i] = value;
}

static void print(uint32_t *pixels, int stride, int x, int y, const char *text, uint32_t color)
{
    for (; *text && x <= stride - FONT_WIDTH; ++text, x += FONT_WIDTH) {
        int glyph = *text >= 32 && *text < 127 ? *text - 32 : '?' - 32;
        for (int j = 0; j < FONT_HEIGHT; ++j)
            for (int i = 0; i < FONT_WIDTH; ++i)
                if (font_glyphs[glyph * FONT_HEIGHT + j] >> (FONT_WIDTH - 1 - i) & 1)
                    pixels[(y + j) * stride + x + i] = color;
    }
}

void menu_draw(struct menu *m)
{
    struct page page;
    uint32_t *out = m->pixels;
    memset(m->pixels, 0, sizeof m->pixels);
    if (!m->depth) return;
    int at = m->stack[m->depth - 1].at;
    make_page(m, m->stack[m->depth - 1].page, &page);
    if (page.count && at >= page.count) at = m->stack[m->depth - 1].at = page.count - 1;
    int height = page_height(&page), top = (MENU_HEIGHT - height) / 2;
    int right = LEFT + WIDTH - 10;
    fill(out, MENU_WIDTH, LEFT, top, WIDTH, height, panel_color);
    fill(out, MENU_WIDTH, LEFT, top, WIDTH, TITLE, title_color);
    print(out, MENU_WIDTH, LEFT + 10, top + 5, page.title, white);
    for (int i = 0; i < page.count; ++i) {
        const struct item *item = &page.items[i];
        char value[48];
        int y = top + FIRST + i * LINE;
        if (i == at) fill(out, MENU_WIDTH, LEFT + 4, y - 2, WIDTH - 8, LINE, cursor_color);
        print(out, MENU_WIDTH, LEFT + 10, y, item->text, i == at ? white : text_color);
        snprintf(value, sizeof value, item->adjust ? "< %s >" : "%s", item->value);
        print(out, MENU_WIDTH, right - (int)strlen(value) * FONT_WIDTH, y, value,
              i == at ? bright_color : value_color);
    }
    for (int i = 0; i < TEXT_ROWS && at + i < page.line_count; ++i)
        print(out, MENU_WIDTH, LEFT + 10, top + FIRST + i * TEXT_LINE, page.lines[at + i], text_color);
    const char *hint = !page.line_count ? "Arrows, Return, Escape"
                     : page.line_count > TEXT_ROWS ? "Up and down scroll, Escape goes back"
                     : "Escape goes back";
    char last[(WIDTH - 20) / FONT_WIDTH + 1];
    snprintf(last, sizeof last, "%.63s", m->message[0] ? m->message : hint);
    print(out, MENU_WIDTH, LEFT + 10, top + height - 20, last,
          m->message[0] ? bright_color : hint_color);
}

void menu_draw_side(int side, uint32_t pixels[MENU_SIDE_WIDTH * MENU_HEIGHT])
{
    const int stride = MENU_SIDE_WIDTH;
    char line[64];
    int y = 28;
    fill(pixels, stride, 0, 0, stride, MENU_HEIGHT, panel_color);
    fill(pixels, stride, 0, 0, stride, TITLE, title_color);
    print(pixels, stride, 8, 5, side ? "GAMEPAD" : "KEYBOARD AND MOUSE", white);
    if (!side) {
        for (size_t i = 0; i < sizeof keyboard / sizeof *keyboard; ++i, y += TEXT_LINE)
            print(pixels, stride, 8, y, keyboard[i], text_color);
        return;
    }
    for (size_t i = 0; i < sizeof buttons / sizeof *buttons; ++i, y += TEXT_LINE) {
        snprintf(line, sizeof line, "%-8s%-14s%s", buttons[i].name,
                 action_of(buttons[i].button, 0, 0), action_of(buttons[i].button, 0, 1));
        print(pixels, stride, 8, y, line, text_color);
    }
    y += 6;
    static const char *const rest[] = {
        "First column alone, second", "with RB. LB has more: see", "Controls in the menu.", "",
        "Left stick   pitch and roll", "Right stick  throttle, rudder", "R click      recenter",
        "Start        this menu"};
    for (size_t i = 0; i < sizeof rest / sizeof *rest; ++i, y += TEXT_LINE)
        print(pixels, stride, 8, y, rest[i], text_color);
}
