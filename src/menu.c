/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "menu.h"

#include "font.h"
#include "gamepad_map.h"

#include <stdio.h>
#include <string.h>

enum {
    LINE = 22, LEFT = 40, WIDTH = MENU_WIDTH - 2 * LEFT, TITLE = 24, FIRST = 34, FOOT = 30,
    ROWS = 13, MAX_ITEMS = MENU_STATES + 1, TEXT_LINE = 14, TEXT_ROWS = 20, MAX_LINES = 40, LINE_CHARS = 96,
    /* Pages with saved states are wider, for the picture. */
    STATE_LEFT = 6, STATE_ROWS = 10, PICTURE = 160, PICTURE_HIGH = 120
};

static const float ITEM_SIZE = 13, STATE_SIZE = 11.5f, TEXT_SIZE = 10.5f, SIDE_SIZE = 10;
/* Where the columns of a page of text begin. */
static const int key_columns[] = {0, 90, 0, 0, 0}, pad_columns[] = {0, 62, 144, 226, 306},
                 side_columns[] = {0, 72, 0, 0, 0}, side_pad_columns[] = {0, 60, 144, 0, 0};

/* 0xAABBGGRR */
static const uint32_t panel_color = 0xf0202818, title_color = 0xff2c5c34,
                      cursor_color = 0xff386c40, white = 0xffffffff, text_color = 0xffc8d8cc,
                      value_color = 0xffa8c0ac, hint_color = 0xff88a08c, bright_color = 0xff70e0ff;

struct item {
    char text[88], value[40];
    int page;               /* to open, or -1 */
    bool close, adjust;
    enum menu_action action;
    enum setting setting;
    int step, low, high;
    const struct saved_state *state;
};

struct page {
    const char *title;
    bool states;            /* a list of them */
    struct item items[MAX_ITEMS];
    int count;
    /* Pages of text have lines instead of items. */
    char lines[MAX_LINES][LINE_CHARS];  /* columns end with a tab */
    int line_count;
    const int *columns;
};

static const char *const keyboard[] = {
    "Mouse\tpitch and roll",
    "+  -\tthrottle",
    "Shift < >\trudder",
    "G\tlanding gear",
    "F  D\tflaps down, up",
    "Space\tbrakes",
    "S\tstability (SAS)",
    "A\tautopilot",
    "M\tmaster arm",
    "Tab\tnext target",
    "Return\tlock or release",
    "Backspace\tdrop the lock",
    "Num 0\tcannon",
    "F1-F11\tweapon station",
    "F12\tno station",
    "9  0\tHUD mode",
    "E\tECM",
    ";  '\tchaff, flare",
    "1 - 7\tviews",
    "Arrows\tlook around",
    "Ctrl\tcockpit hand",
    "Esc, Alt+T\ttactical map",
    "",
    "Pause\tthis menu, also Alt+M",
    "Alt+S  Alt+L\tquick save, load",
    "Alt+Enter\tfull screen",
    "Ctrl+R\trecenter the headset",
};

static const struct { unsigned action; const char *text; } actions[] = {
    {0x0d, "lock/release"}, {0x08, "drop the lock"}, {0x09, "next target"}, {'M', "master arm"},
    {GP_LIVE_MAP, "tactical map"}, {'0', "HUD mode +"}, {'9', "HUD mode -"}, {'G', "gear"},
    {'F', "flaps down"}, {'D', "flaps up"}, {0x20, "brakes"}, {0x60, "cannon"},
    {0xbb, "throttle up"}, {0xbd, "throttle down"},
    {'A', "autopilot"}, {'S', "SAS"}, {'T', "TACAN"}, {'E', "ECM"}, {GP_ALT | 'I', "panel"},
    {'L', "lights"}, {GP_ALT | 'C', "HUD color"}, {GP_REPEAT | 0xdb, "trim up"},
    {GP_REPEAT | 0xdd, "trim down"}, {GP_REPEAT | GP_SHIFT | 0xdb, "trim left"},
    {GP_REPEAT | GP_SHIFT | 0xdd, "trim right"}, {'Z', "L fire ext."}, {'X', "R fire ext."},
    {GP_REPEAT | 0x21, "HUD brighter"}, {GP_REPEAT | 0x22, "HUD darker"},
    {'C', "gun rate"}, {0xba, "chaff"}, {0xde, "flare"}, {GP_NEXT_RELEASE, "release mode"},
    {0x7b, "no station"}, {'1', "cockpit"}, {GP_REAR_VIEW, "rear view"}, {'H', "RWR hand-off"},
    {'W', "waypoint"}, {GP_LAST_STATION, "station -"}, {GP_NEXT_STATION, "station +"},
    {GP_SHIFT | 0x28, "zoom out"}, {GP_SHIFT | 0x26, "zoom in"}, {0x26, "look up"},
    {0x28, "look down"}, {0x25, "look left"}, {0x27, "look right"},
    {0x6a, "MFD off"}, {0x6d, "MFD damage"}, {0x6b, "MFD TV"}, {'B', "altimeter"},
    {GP_ALT | 'H', "HUD frame"}, {GP_ALT | 'J', "jettison all"}, {GP_ALT | 'E', "eject"},
    {0xdc, "center trim"}, {'N', "+30 minutes"}, {GP_SHIFT | 'N', "-30 minutes"},
};

static const struct { int button; const char *name; } buttons[] = {
    {GP_A, "A"}, {GP_B, "B"}, {GP_X, "X"}, {GP_Y, "Y"}, {GP_RT, "RT"}, {GP_LT, "LT"},
    {GP_DUP, "Up"}, {GP_DDOWN, "Down"}, {GP_DLEFT, "Left"}, {GP_DRIGHT, "Right"},
    {GP_SUP, "R stick up"}, {GP_SDOWN, "down"}, {GP_SLEFT, "left"}, {GP_SRIGHT, "right"},
    {GP_LSTICK, "L click"}, {GP_RSTICK, "R click"}, {GP_BACK, "Back"},
};

const char *menu_action_of(int button, int lb, int rb)
{
    unsigned action = gamepad_action(button, lb, rb);
    if (!lb && !rb && (button == GP_SLEFT || button == GP_SRIGHT)) return "rudder";
    if (!lb && !rb && button == GP_RSTICK) return "recenter VR";
    for (size_t i = 0; action && i < sizeof actions / sizeof *actions; ++i)
        if (actions[i].action == action) return actions[i].text;
    return "";
}

static struct item *add(struct page *page, const char *text)
{
    struct item *item = &page->items[page->count++];
    item->page = -1;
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
        snprintf(page->lines[page->line_count++], LINE_CHARS, "%.95s", text);
}

static void add_state(struct page *page, const struct saved_state *state, enum menu_action action)
{
    struct item *item = add(page, "");
    snprintf(item->text, sizeof item->text, "%s%s  %s", state->quick ? "Quick  " : "", state->when,
             state->where);
    item->state = state;
    item->action = action;
}

static void make_page(const struct menu *m, enum menu_page which, struct page *page)
{
    static const char *const off_on[] = {"off", "on"};
    static const char *const views[] = {"original", "OpenGL", "new renderer"};
    static const char *const cockpits[] = {"original", "3D"};
    static const char *const shadows[] = {"flat", "true"};
    static const char *const mirrors[] = {"cockpit", "left eye", "right eye", "both eyes"};
    static const char *const headsets[] = {"off", "on", "auto"};
    char line[128];
    memset(page, 0, sizeof *page);
    switch (which) {
    case PAGE_MAIN:
        page->title = "A-10 Cuba!";
        add(page, "Continue")->close = true;
        if (m->can_save) add_page(page, "Save...", PAGE_SAVE);
        if (m->can_load) add_page(page, "Load...", PAGE_LOAD);
        if (m->can_map) add_action(page, "Tactical map", MENU_MAP);
        if (m->viewing) add_action(page, "Return to the cockpit", MENU_COCKPIT);
        add_page(page, "Graphics...", PAGE_GRAPHICS);
        add_page(page, "Sound...", PAGE_SOUND);
        add_page(page, "Controls...", PAGE_CONTROLS);
        if (m->has_headset) add_page(page, "Headset...", PAGE_HEADSET);
        if (m->flying) add_action(page, "Restart the mission", MENU_RESTART);
        if (m->can_plan) add_action(page, m->flying ? "Edit flight paths and restart"
                                                   : "Edit flight paths", MENU_PLAN);
        if (m->can_start) add_action(page, "Choose another mission", MENU_START);
        add_action(page, "Quit", MENU_QUIT);
        break;
    case PAGE_GRAPHICS:
        page->title = "Graphics";
        add_setting(m, page, "Full screen", SET_FULLSCREEN, 1, 0, 1, off_on);
        if (m->has_opengl)
            add_setting(m, page, "3D view", SET_POLYGONS, 1, 0, 2, views);
        if (m->has_opengl && m->settings->now[SET_POLYGONS] == 2)
            add_setting(m, page, "Cockpit", SET_COCKPIT, 1, 0, 1, cockpits);
        if (m->has_opengl && m->settings->now[SET_POLYGONS] == 2)
            add_setting(m, page, "Shadows", SET_SHADOWS, 1, 0, 1, shadows);
        if (!m->has_opengl)
            snprintf(add(page, "3D view")->value, 40, "original (no OpenGL 3.3)");
        add_setting(m, page, "Wait for the monitor (vsync)", SET_VSYNC, 1, 0, 1, off_on);
        break;
    case PAGE_SOUND:
        page->title = "Sound";
        add_setting(m, page, "Volume", SET_VOLUME, 10, 0, 100, NULL);
        add_setting(m, page, "Mute", SET_MUTE, 1, 0, 1, off_on);
        break;
    case PAGE_CONTROLS:
        page->title = "Controls";
        add_page(page, "Keyboard and mouse...", PAGE_KEYBOARD);
        add_page(page, "Gamepad...", PAGE_GAMEPAD);
        add_setting(m, page, "Help while LB or RB is held", SET_PAD_HELP, 1, 0, 1, off_on);
        snprintf(add(page, "Connected gamepad")->value, 40, "%.39s",
                 m->gamepad[0] ? m->gamepad : "none");
        break;
    case PAGE_KEYBOARD:
        page->title = "Keyboard and mouse";
        page->columns = key_columns;
        for (size_t i = 0; i < sizeof keyboard / sizeof *keyboard; ++i) add_line(page, keyboard[i]);
        break;
    case PAGE_GAMEPAD:
        page->title = "Gamepad";
        page->columns = pad_columns;
        add_line(page, "\talone\twith LB\twith RB\twith both");
        for (size_t i = 0; i < sizeof buttons / sizeof *buttons; ++i) {
            int b = buttons[i].button;
            snprintf(line, sizeof line, "%s\t%s\t%s\t%s\t%s", buttons[i].name,
                     menu_action_of(b, 0, 0), menu_action_of(b, 1, 0), menu_action_of(b, 0, 1),
                     menu_action_of(b, 1, 1));
            add_line(page, line);
        }
        add_line(page, "");
        add_line(page, "Left stick\tpitch and roll");
        add_line(page, "LB+RB\thold one and tap the other: next view");
        add_line(page, "Start\tthis menu");
        break;
    case PAGE_HEADSET: {
        page->title = "Headset";
        struct item *item = add(page, "VR Headset");
        item->adjust = true;
        item->action = MENU_HEADSET;
        snprintf(item->value, sizeof item->value, "%s", headsets[m->headset]);
        if (m->headset == HEADSET_OFF) break;
        add_setting(m, page, "Window shows", SET_VR_MIRROR, 1, 0, 3, mirrors);
        if (m->settings->now[SET_POLYGONS] == 2) {
            add_setting(m, page, "Cockpit", SET_VR_COCKPIT, 1, 0, 1, cockpits);
            add_setting(m, page, "Smooth edges", SET_VR_SMOOTH, 1, 0, 1, off_on);
        }
        add_setting(m, page, "Size of maps and lists", SET_VR_SCREEN, 25, 50, 200, NULL);
        add_action(page, "Recenter (Ctrl+R)", MENU_RECENTER);
        break;
    }
    case PAGE_SAVE:
        page->title = "Save";
        page->states = true;
        add_action(page, "New save", MENU_SAVE);
        for (int i = 0; i < m->state_count; ++i)
            if (!m->states[i]->quick) add_state(page, m->states[i], MENU_SAVE);
        break;
    case PAGE_LOAD:
        page->title = "Load";
        page->states = true;
        for (int i = 0; i < m->state_count; ++i) add_state(page, m->states[i], MENU_LOAD);
        if (!page->count) add(page, "Nothing saved in this flight yet");
        break;
    }
}

static void push(struct menu *m, enum menu_page page)
{
    if (m->depth == MENU_DEPTH) return;
    m->stack[m->depth].page = page;
    m->stack[m->depth].top = 0;
    m->stack[m->depth++].at = 0;
}

void menu_open(struct menu *m)
{
    m->depth = m->confirm = 0;
    m->message[0] = 0;
    push(m, PAGE_MAIN);
}

/* What loses something has to be done twice in a row. */
static bool confirmed(struct menu *m, int before, enum menu_action action, const char *question)
{
    if (before == (int)action) return true;
    m->confirm = action;
    snprintf(m->message, sizeof m->message, "%s", question);
    return false;
}

enum menu_action menu_key(struct menu *m, enum menu_key key)
{
    struct page page;
    if (!m->depth) return MENU_NOTHING;
    int *at = &m->stack[m->depth - 1].at;
    make_page(m, m->stack[m->depth - 1].page, &page);
    int before = m->confirm;
    m->confirm = 0;
    m->message[0] = 0;
    if (page.count && *at >= page.count) *at = page.count - 1;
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
    m->process = item->state ? item->state->process : 0;
    if (key == MENU_DELETE && item->state)
        return confirmed(m, before, MENU_REMOVE, "Delete this state? Press again to do it.")
               ? MENU_REMOVE : MENU_NOTHING;
    if (key != MENU_SELECT) return MENU_NOTHING;
    if (item->action == MENU_SAVE) {
        if (item->state && !confirmed(m, before, MENU_SAVE, "Select again to replace this state."))
            return MENU_NOTHING;
        if (!item->state && m->state_count == MENU_STATES) {
            snprintf(m->message, sizeof m->message, "The list is full. Replace or delete a state.");
            return MENU_NOTHING;
        }
    }
    if (item->close || (item->action >= MENU_MAP && item->action <= MENU_COCKPIT)) m->depth = 0;
    if (item->page >= 0) push(m, (enum menu_page)item->page);
    if (item->action >= MENU_RESTART && m->flying &&
        !confirmed(m, before, item->action, m->state_count
                   ? "This ends the flight and deletes its saved states. Select again."
                   : "This ends the flight. Select again to do it.")) return MENU_NOTHING;
    return item->action;
}

static int page_height(const struct page *page)
{
    if (page->states) return FIRST + LINE * STATE_ROWS + FOOT;
    if (!page->line_count) return FIRST + LINE * page->count + FOOT;
    int rows = page->line_count < TEXT_ROWS ? page->line_count : TEXT_ROWS;
    return FIRST + TEXT_LINE * rows + FOOT;
}

/* The entries that fit: from *TOP, with the selected one among them. */
static int visible_rows(const struct page *page, int at, int *top)
{
    int rows = page->states ? STATE_ROWS : ROWS;
    if (*top > at) *top = at;
    if (*top < at - rows + 1) *top = at - rows + 1;
    if (*top > page->count - rows) *top = page->count - rows;
    if (*top < 0) *top = 0;
    return page->count - *top < rows ? page->count - *top : rows;
}

static int row_width(const struct page *page)
{
    return page->states ? MENU_WIDTH - 2 * STATE_LEFT - PICTURE - 12 : WIDTH;
}

bool menu_point(struct menu *m, int x, int y)
{
    struct page page;
    if (!m->depth) return false;
    make_page(m, m->stack[m->depth - 1].page, &page);
    int row = y - (MENU_HEIGHT - page_height(&page)) / 2 - FIRST;
    int left = page.states ? STATE_LEFT : LEFT, *at = &m->stack[m->depth - 1].at;
    int *top = &m->stack[m->depth - 1].top, rows = visible_rows(&page, *at, top);
    if (page.line_count || row < 0 || row >= rows * LINE || x < left || x >= left + row_width(&page))
        return false;
    if (*at != *top + row / LINE) m->confirm = 0;
    *at = *top + row / LINE;
    return true;
}

/* A picture that is WIDTH units wide. */
struct canvas {
    uint32_t *pixels;
    int width;
};

static void fill(struct canvas c, int x, int y, int width, int height, uint32_t color)
{
    uint32_t alpha = color >> 24, value = alpha << 24;
    for (int shift = 0; shift < 24; shift += 8)
        value |= ((color >> shift & 0xff) * alpha / 255) << shift;
    for (int j = y * MENU_SCALE; j < (y + height) * MENU_SCALE; ++j)
        for (int i = x * MENU_SCALE; i < (x + width) * MENU_SCALE; ++i)
            c.pixels[j * c.width * MENU_SCALE + i] = value;
}

/* Y is the middle of the line. */
static void print(struct canvas c, float x, float y, float size, enum font_face face,
                  const char *text, uint32_t color)
{
    font_print(c.pixels, c.width * MENU_SCALE, MENU_HEIGHT * MENU_SCALE, x * MENU_SCALE,
               y * MENU_SCALE, size * MENU_SCALE, face, text, color);
}

static void print_columns(struct canvas c, int x, int y, float size, const int *columns,
                          const char *line)
{
    char part[LINE_CHARS];
    for (int i = 0; i < 5; ++i) {
        size_t n = strcspn(line, "\t");
        snprintf(part, sizeof part, "%.*s", (int)n, line);
        print(c, (float)(x + columns[i]), (float)y + TEXT_LINE / 2.0f, size, FONT_PLAIN, part,
              i ? text_color : value_color);
        if (!line[n]) return;
        line += n + 1;
    }
}

static unsigned long long hash(unsigned long long h, const void *data, size_t size)
{
    const unsigned char *p = data;
    while (size--) h = (h ^ *p++) * 0x100000001b3ull;
    return h;
}

static void draw_picture(struct canvas c, int x, int y, const struct saved_state *state)
{
    fill(c, x, y, PICTURE, PICTURE_HIGH, 0xff000000);
    int left = x * MENU_SCALE + (STATE_WIDTH - state->width) / 2;
    int top = y * MENU_SCALE + (STATE_HEIGHT - state->height) / 2;
    for (int j = 0; j < state->height; ++j)
        memcpy(c.pixels + (top + j) * c.width * MENU_SCALE + left,
               state->picture + j * state->width, (size_t)state->width * sizeof *state->picture);
}

void menu_draw(struct menu *m)
{
    struct page page;
    struct canvas out = {m->pixels, MENU_WIDTH};
    if (!m->depth) return;
    int at = m->stack[m->depth - 1].at;
    make_page(m, m->stack[m->depth - 1].page, &page);
    if (page.count && at >= page.count) at = m->stack[m->depth - 1].at = page.count - 1;
    unsigned long long now = hash(0xcbf29ce484222325ull, &page, sizeof page);
    now = hash(hash(now, &at, sizeof at), m->message, strlen(m->message));
    int *first = &m->stack[m->depth - 1].top, rows = visible_rows(&page, at, first);
    now = hash(now, first, sizeof *first);
    const struct saved_state *state = page.count ? page.items[at].state : NULL;
    if (state) now = hash(hash(now, &state->process, sizeof(int)), &state->width, sizeof(int));
    if (m->revision && now == m->drawn) return;
    m->drawn = now;
    ++m->revision;
    memset(m->pixels, 0, sizeof m->pixels);
    int height = page_height(&page), top = (MENU_HEIGHT - height) / 2;
    int left = page.states ? STATE_LEFT : LEFT, width = MENU_WIDTH - 2 * left;
    int wide = row_width(&page), right = left + wide - 12;
    fill(out, left, top, width, height, panel_color);
    fill(out, left, top, width, TITLE, title_color);
    print(out, (float)left + 12, (float)top + TITLE / 2.0f, 14, FONT_BOLD, page.title, white);
    if (state) draw_picture(out, left + width - PICTURE - 8, top + FIRST, state);
    for (int row = 0; row < rows; ++row) {
        int i = *first + row;
        const struct item *item = &page.items[i];
        char value[48];
        float y = (float)(top + FIRST + row * LINE) + LINE / 2.0f;
        float size = page.states ? STATE_SIZE : ITEM_SIZE;
        while (size > 8 && font_width(FONT_PLAIN, size, item->text) > (float)wide - 20) size -= 0.5f;
        if (i == at) fill(out, left + 5, top + FIRST + row * LINE, wide - 10, LINE, cursor_color);
        print(out, (float)left + 12, y, size, FONT_PLAIN, item->text, i == at ? white : text_color);
        snprintf(value, sizeof value, item->adjust ? "< %s >" : "%s", item->value);
        print(out, (float)right - font_width(FONT_PLAIN, ITEM_SIZE, value), y, ITEM_SIZE,
              FONT_PLAIN, value, i == at ? bright_color : value_color);
    }
    for (int i = 0; i < TEXT_ROWS && at + i < page.line_count; ++i)
        print_columns(out, LEFT + 12, top + FIRST + i * TEXT_LINE, TEXT_SIZE, page.columns,
                      page.lines[at + i]);
    char more[80];
    snprintf(more, sizeof more, "%d of %d   Delete (gamepad X) removes, Escape goes back", at + 1,
             page.count);
    const char *hint = state ? more : !page.line_count ? "Arrows, Return, Escape"
                     : page.line_count > TEXT_ROWS ? "Up and down scroll, Escape goes back"
                     : "Escape goes back";
    print(out, (float)left + 12, (float)(top + height) - 13, TEXT_SIZE, FONT_PLAIN,
          m->message[0] ? m->message : hint, m->message[0] ? bright_color : hint_color);
}

void menu_draw_notice(uint32_t pixels[MENU_WIDTH * MENU_HEIGHT * MENU_SCALE * MENU_SCALE],
                      const char *text)
{
    struct canvas out = {pixels, MENU_WIDTH};
    memset(pixels, 0, MENU_WIDTH * MENU_HEIGHT * MENU_SCALE * MENU_SCALE * sizeof *pixels);
    if (!text) return;
    int width = (int)font_width(FONT_PLAIN, ITEM_SIZE, text) + 24, x = (MENU_WIDTH - width) / 2;
    fill(out, x, MENU_HEIGHT - 2 * LINE, width, LINE, panel_color);
    print(out, (float)x + 12, MENU_HEIGHT - 1.5f * LINE, ITEM_SIZE, FONT_PLAIN, text, white);
}

void menu_draw_side(int side, uint32_t pixels[MENU_SIDE_WIDTH * MENU_HEIGHT * MENU_SCALE *
                                              MENU_SCALE])
{
    struct canvas out = {pixels, MENU_SIDE_WIDTH};
    char line[LINE_CHARS];
    int y = 27, step = TEXT_LINE - 1;
    fill(out, 0, 0, MENU_SIDE_WIDTH, MENU_HEIGHT, panel_color);
    fill(out, 0, 0, MENU_SIDE_WIDTH, TITLE, title_color);
    print(out, 8, TITLE / 2.0f, 13, FONT_BOLD, side ? "Gamepad" : "Keyboard and mouse", white);
    if (!side) {
        step = (MENU_HEIGHT - y) / (int)(sizeof keyboard / sizeof *keyboard);
        for (size_t i = 0; i < sizeof keyboard / sizeof *keyboard; ++i, y += step)
            print_columns(out, 8, y, SIDE_SIZE, side_columns, keyboard[i]);
        return;
    }
    print_columns(out, 8, y, SIDE_SIZE, side_pad_columns, "\talone\twith RB");
    y += step;
    for (size_t i = 0; i < sizeof buttons / sizeof *buttons; ++i, y += step) {
        snprintf(line, sizeof line, "%s\t%s\t%s", buttons[i].name,
                 menu_action_of(buttons[i].button, 0, 0), menu_action_of(buttons[i].button, 0, 1));
        print_columns(out, 8, y, SIDE_SIZE, side_pad_columns, line);
    }
    y += 6;
    static const char *const rest[] = {
        "Left stick\tpitch and roll", "RB, tap LB\tnext view", "Start\tthis menu",
        "LB has more: see Controls in the menu."};
    for (size_t i = 0; i < sizeof rest / sizeof *rest; ++i, y += step)
        print_columns(out, 8, y, SIDE_SIZE, side_columns, rest[i]);
}
