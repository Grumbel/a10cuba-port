/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* Start screen: choose a game and mission, and add the original game files.
   tools/a10import.py unpacks those. */
#include "start_menu.h"

#include "app.h"
#include "app_hooks.h"
#include "arenas.h"
#include "briefing.h"
#include "mission_goals.h"
#include "loadout.h"
#include "replays.h"
#include "text.h"
#include "ui_screens.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { WIDTH = 640, HEIGHT = 400, GAMES = 6, ARENAS = 4, REPLAYS = 5, TRAINING = 4, MAX_MISSIONS = 16,
       ROW = 16, TEXT_ROWS = 20 };

/* Sizes in the 640x400 units of this screen. */
static const float TEXT = 11, SMALL = 9.5f, LINE = 14.5f, BRIEFING = 280;

typedef struct {
    const char *name, *label;
    bool ready;
    int count, selected;
    char titles[MAX_MISSIONS][40];
} Game;

typedef enum { DO_NONE, DO_GAME, DO_MISSION, DO_ADD, DO_WEAPONS, DO_PLAN, DO_FLY } Action;

typedef struct {
    SDL_FRect box;
    Action action;
    int arg;
} Button;

typedef struct {
    SDL_Renderer *renderer;
    const char *data, *game_dir, *ui_dir, *importer;
    const char *const *find;    /* folders to look for games in, null-terminated */
    Game games[GAMES];
    int game, scroll, lines;
    char *briefing;         /* text, or null if there is a picture */
    SDL_Texture *picture;
    Button buttons[64];
    int nbuttons;
    float mouse_x, mouse_y;
    bool mouse, pad;        /* the pointer is in use; the gamepad was used last */
    float tilt, scrolled;   /* right stick, and the part of a line it has scrolled */
    SDL_Process *process;   /* a running import */
    char log[2048];
    bool failed;
    bool confirm;           /* Delete was pressed once */
    Uint32 file_event;
    bool running;
    Action result;
} Menu;

static const char *const cuba_titles[MAX_MISSIONS] = {
    "Training: Takeoff", "Training: Landing", "Training: Air-Ground", "Training: Air-Air",
    "1 Airstrike", "2 Blockade", "3 The Breech", "4 No Brainer", "5 Drop Zone",
    "6 Smoke 'em", "7 Bridge Buster", "8 The Red Eye", "9 Out'a Business", "10 Deep Six",
    "11 Wreckin' Reactor", "12 Canyon Run"};

const char *start_menu_title(int mission)
{
    if (arena_of(mission - 1) >= 0) return arena_title(mission - 1);
    return mission >= 1 && mission <= MAX_MISSIONS ? cuba_titles[mission - 1] : "";
}

static const char need_cuba[] =
    "A-10 Cuba! is not set up yet.\n\n"
    "You need the game's CD as an image file, for example\n"
    "\"A-10 Cuba! (1996)(Activision).iso\".\n\n"
    "Drop it on this window, or press \"Add game file\". It is unpacked once; "
    "the image is not needed again.\n\n"
    "A folder with A10Cuba.exe works too.";
static const char need_mac[] =
    "These missions come from the Mac game A-10 Attack!.\n\n"
    "You need its archive, for example a10_attack.sit (version 1.1 or 1.5).\n\n"
    "Drop it on this window, or press \"Add game file\". It is unpacked and "
    "converted once. No Mac or emulator is needed.\n\n"
    "Updates and patches do not contain the missions.";
static const char need_both[] =
    "\n\nThe missions fly in the A-10 Cuba! simulator, so that game has to be "
    "set up as well.";

static Game *current(Menu *m)
{
    return &m->games[m->game];
}

/* The game needs the files of A-10 Attack!. */
static bool from_mac(const Menu *m)
{
    return m->game != 0 && m->game != ARENAS && m->game != REPLAYS;
}

/* The selected mission as an entry of the game's list, from 1. The missions
 * of a theater follow the training there. */
static int list_entry(Menu *m)
{
    return current(m)->selected + 1 + (from_mac(m) ? TRAINING : m->game == ARENAS ? ARENA_FIRST : 0);
}

static const char *theater(Menu *m)
{
    return from_mac(m) ? current(m)->name : NULL;
}

static char *load_text(const Menu *m, const char *game, const char *file)
{
    char path[4096];
    snprintf(path, sizeof path, "%s/theaters/%s/%s", m->data, game, file);
    return SDL_LoadFile(path, NULL);
}

/* The text of one of Cuba's briefings, which are green on black. */
static char *read_picture(SDL_Surface *surface)
{
    size_t area = (size_t)surface->w * (size_t)surface->h;
    unsigned char *ink = malloc(area);
    char *text = NULL, *copy = NULL;
    for (size_t i = 0; ink && i < area; ++i) {
        Uint8 r, g, b, a;
        SDL_ReadSurfacePixel(surface, (int)i % surface->w, (int)i / surface->w, &r, &g, &b, &a);
        ink[i] = r + g + b > 100;
    }
    if (ink) text = briefing_read(ink, surface->w, surface->h);
    if (text) copy = SDL_strdup(text);
    free(text);
    free(ink);
    return copy;
}

char *start_menu_briefing(const char *data, const char *ui_dir, const char *theater, int mission)
{
    char path[4096];
    if (theater) {
        if (!data) return NULL;
        snprintf(path, sizeof path, "%s/theaters/%s/briefing%d.txt", data, theater, mission);
        return SDL_LoadFile(path, NULL);
    }
    if (!ui_dir) return NULL;
    snprintf(path, sizeof path, "%s/bmp/MISDESC%d.bmp", ui_dir, mission - 1);
    SDL_Surface *surface = SDL_LoadBMP(path);
    char *text = surface ? read_picture(surface) : NULL;
    SDL_DestroySurface(surface);
    return text;
}

static const char *const names[GAMES][2] = {
    {"cuba", "A-10 Cuba!"}, {"germany", "Germany"}, {"redflag", "Red Flag"},
    {"quickstart", "Quick Start"}, {"arenas", "Network arenas"}, {"replays", "Replays"}};

/* The flight, in place of a briefing. */
static void show_replay(Menu *m)
{
    const struct replay *r = replays_get(m->games[REPLAYS].selected);
    char when[32], length[16], weapons[64] = "as usual";
    if (!r) {
        m->briefing = SDL_strdup("No flights yet.\n\nEach flight is recorded. The last ones and "
                                 "those that you keep are listed here.");
        return;
    }
    strftime(when, sizeof when, "%Y-%m-%d %H:%M", localtime(&r->when));
    replay_time(r->log.steps, length, sizeof length);
    if (r->has_loadout) ui_weapons_name(r->loadout.stations, weapons, sizeof weapons);
    const char *game = names[0][1];
    for (int i = 1; i < ARENAS; ++i)
        if (!strcmp(names[i][0], r->theater)) game = names[i][1];
    SDL_asprintf(&m->briefing, "%s\n%s\n\nFlown: %s\nLength: %s\nWeapons: %s\n%s%s\n%s",
                 r->title, game, when, length, weapons,
                 r->planned ? "With your flight paths\n" : "",
                 r->log.result > 0 ? "Mission won\n" : r->log.result < 0 ? "Mission lost\n" : "",
                 r->kept ? "Kept until you delete it." :
                 "Will be removed after some more flights, unless you keep it.");
}

/* The win conditions above the briefing. */
static void add_goals(Menu *m, const char *theater, int entry)
{
    const char *win, *lose;
    char *text = NULL;
    if (!m->briefing || !mission_goals_describe(mission_goals_scenario(theater, entry), &win, &lose))
        return;
    if (SDL_asprintf(&text, "To win: %s\n%s%s%s\n%s", win, lose ? "Lost if: " : "", lose ? lose : "",
                     lose ? "\n" : "", m->briefing) < 0)
        return;
    SDL_free(m->briefing);
    m->briefing = text;
}

static void show_mission(Menu *m)
{
    Game *g = current(m);
    char name[4096];
    SDL_free(m->briefing);
    SDL_DestroyTexture(m->picture);
    m->briefing = NULL;
    m->picture = NULL;
    m->scroll = 0;
    m->confirm = false;
    if (m->failed) {
        m->failed = false;
        m->log[0] = 0;
    }
    if (!g->ready || !m->games[0].ready) {
        SDL_asprintf(&m->briefing, "%s%s", from_mac(m) && !g->ready ? need_mac : need_cuba,
                     from_mac(m) && !g->ready && !m->games[0].ready ? need_both : "");
    } else if (m->game == 0) {
        m->briefing = start_menu_briefing(m->data, m->ui_dir, NULL, g->selected + 1);
        snprintf(name, sizeof name, "%s/bmp/MISDESC%d.bmp", m->ui_dir, g->selected);
        SDL_Surface *surface = m->briefing ? NULL : SDL_LoadBMP(name);
        if (surface) {
            m->picture = SDL_CreateTextureFromSurface(m->renderer, surface);
        }
        SDL_DestroySurface(surface);
        if (m->picture) SDL_SetTextureScaleMode(m->picture, SDL_SCALEMODE_LINEAR);
        else if (!m->briefing) m->briefing = SDL_strdup(g->titles[g->selected]);
        add_goals(m, NULL, g->selected + 1);
    } else if (m->game == REPLAYS) {
        show_replay(m);
    } else if (m->game == ARENAS) {
        m->briefing = SDL_strdup(arena_briefing(ARENA_FIRST + g->selected));
    } else {
        m->briefing = start_menu_briefing(m->data, m->ui_dir, g->name, g->selected + 1);
        if (!m->briefing) m->briefing = SDL_strdup("This mission has no briefing.");
        add_goals(m, g->name, g->selected + 1);
    }
}

/* See which games are there. */
static void refresh(Menu *m)
{
    char path[4096];
    for (int i = 0; i < GAMES; ++i) {
        Game *g = &m->games[i];
        g->name = names[i][0];
        g->label = names[i][1];
        g->count = 0;
        if (i == 0) {
            snprintf(path, sizeof path, "%s/A10Cuba.exe", m->game_dir);
            g->ready = SDL_GetPathInfo(path, NULL);
            for (; g->ready && g->count < MAX_MISSIONS; ++g->count) {
                snprintf(g->titles[g->count], sizeof g->titles[0], "%s", cuba_titles[g->count]);
            }
        } else if (i == ARENAS) {
            g->ready = m->games[0].ready;
            for (; g->ready && g->count < ARENA_COUNT; ++g->count) {
                snprintf(g->titles[g->count], sizeof g->titles[0], "%s",
                         arena_title(ARENA_FIRST + g->count));
            }
        } else if (i == REPLAYS) {
            g->ready = m->games[0].ready;
            replays_refresh();
            g->count = g->ready ? replays_count() : 0;
        } else {
            char *text = load_text(m, g->name, "titles.txt");
            for (const char *p = text; p && *p && g->count < MAX_MISSIONS; ++g->count) {
                size_t n = strcspn(p, "\n");
                snprintf(g->titles[g->count], sizeof g->titles[0], "%d %.*s", g->count + 1,
                         (int)n, p);
                p += n + (p[n] == '\n');
            }
            SDL_free(text);
            g->ready = g->count > 0;
        }
        if (g->selected >= g->count) g->selected = 0;
    }
    show_mission(m);
}

/* Import FILE, or look around for games if it is null. */
static void start_import(Menu *m, const char *file)
{
    const char *args[24];
    int n = 0;
    if (m->process || !m->importer) return;
    args[n++] = "python3";
    args[n++] = "-I";
    args[n++] = m->importer;
    args[n++] = "--data";
    args[n++] = m->data;
    if (file) {
        args[n++] = "--";
        args[n++] = file;
    } else {
        args[n++] = "--find";
        args[n++] = "--";
        for (const char *const *f = m->find; *f && n < 23; ++f) args[n++] = *f;
    }
    args[n] = NULL;
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void *)args);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    m->process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    show_mission(m);
    m->log[0] = 0;
    if (!m->process) {
        m->failed = true;
        SDL_free(m->briefing);
        m->briefing = SDL_strdup("Could not start python3 to unpack the files.");
    }
}

/* Collect the importer's messages; they are what the window shows. */
static void poll_import(Menu *m)
{
    char chunk[256];
    int code = 0;
    if (!m->process) return;
    SDL_IOStream *out = SDL_GetProcessOutput(m->process);
    size_t used = strlen(m->log), n;
    bool ended = SDL_WaitProcess(m->process, false, &code);
    while (out && (n = SDL_ReadIO(out, chunk, sizeof chunk)) > 0) {
        if (used + n < sizeof m->log) {
            memcpy(m->log + used, chunk, n);
            used += n;
            m->log[used] = 0;
        }
    }
    if (ended) {
        SDL_DestroyProcess(m->process);
        m->process = NULL;
        m->failed = false;
        refresh(m);
        m->failed = code != 0;
        if (m->failed) {    /* the panel has room for the whole explanation */
            SDL_free(m->briefing);
            m->briefing = SDL_strdup(m->log);
        }
    }
}

static void SDLCALL file_chosen(void *data, const char *const *files, int filter)
{
    /* May run on another thread. */
    Menu *m = data;
    SDL_Event event = {.user = {.type = m->file_event}};
    (void)filter;
    if (files && !*files) return;   /* cancelled */
    event.user.code = files != NULL;
    event.user.data1 = files ? SDL_strdup(*files) : NULL;
    SDL_PushEvent(&event);
}

static void color(Menu *m, int r, int g, int b)
{
    SDL_SetRenderDrawColor(m->renderer, (Uint8)r, (Uint8)g, (Uint8)b, 255);
}

static void add_button(Menu *m, SDL_FRect box, Action action, int arg)
{
    if (m->nbuttons < (int)SDL_arraysize(m->buttons)) {
        m->buttons[m->nbuttons++] = (Button){box, action, arg};
    }
}

static bool under_mouse(const Menu *m, const SDL_FRect *box)
{
    SDL_FPoint at = {m->mouse_x, m->mouse_y};
    return m->mouse && SDL_PointInRectFloat(&at, box);
}

static void row(Menu *m, float x, float y, float w, const char *label, bool selected, bool dim,
                Action action, int arg)
{
    SDL_FRect box = {x, y, w, ROW};
    bool hot = under_mouse(m, &box);
    if (selected) {
        color(m, 30, 90, 30);
        SDL_RenderFillRect(m->renderer, &box);
    }
    if (hot) {
        color(m, 90, 200, 90);
        SDL_RenderRect(m->renderer, &box);
    }
    color(m, dim ? 140 : 60, dim ? 140 : 215, dim ? 140 : 60);
    if (selected || hot) color(m, 235, 255, 235);
    text_draw(m->renderer, x + 5, y + ROW / 2, TEXT, FONT_PLAIN, label);
    add_button(m, box, action, arg);
}

static void push_button(Menu *m, float x, float w, const char *label, bool enabled, Action action)
{
    SDL_FRect box = {x, 336, w, 22};
    bool hot = enabled && under_mouse(m, &box);
    color(m, hot ? 90 : 62, hot ? 94 : 66, hot ? 90 : 62);
    SDL_RenderFillRect(m->renderer, &box);
    color(m, hot ? 90 : 130, hot ? 200 : 134, hot ? 90 : 130);
    SDL_RenderRect(m->renderer, &box);
    color(m, enabled ? 240 : 110, enabled ? 240 : 110, enabled ? 240 : 110);
    text_draw(m->renderer, x + (w - text_width(TEXT, FONT_PLAIN, label)) / 2, 347, TEXT,
              FONT_PLAIN, label);
    if (enabled) add_button(m, box, action, 0);
}

static void panel(Menu *m, float x, float y, float w, float h, const char *title)
{
    SDL_FRect box = {x, y, w, h};
    color(m, 210, 214, 210);
    text_draw(m->renderer, x, y - 8, TEXT, FONT_BOLD, title);
    color(m, 0, 0, 0);
    SDL_RenderFillRect(m->renderer, &box);
    color(m, 110, 114, 110);
    SDL_RenderRect(m->renderer, &box);
}

static bool can_fly(Menu *m)
{
    return !m->process && m->games[0].ready && current(m)->ready && current(m)->count;
}

/* The arenas have no units, so there are no flight paths. */
static bool can_plan(Menu *m)
{
    return can_fly(m) && m->game != ARENAS && m->game != REPLAYS;
}

/* The game's own weapons screen, for the selected mission. */
static void choose_weapons(Menu *m)
{
    struct loadout loadout;
    int accepted = 0, entry = list_entry(m);
    loadout_get(m->game_dir, theater(m), entry, &loadout);
    SDL_SetRenderDrawColor(m->renderer, 0, 0, 0, 255);
    SDL_SetRenderLogicalPresentation(m->renderer, 640, 480, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    int done = ui_weapons_screen(m->renderer, m->ui_dir, m->game_dir, entry - 1, loadout.stations,
                                 &loadout.fuel, &accepted);
    if (done > 0 && accepted) loadout_set(m->game_dir, theater(m), entry, &loadout);
    if (done == 0) m->running = false;
    if (done < 0) {
        m->failed = true;
        SDL_free(m->briefing);
        m->briefing = SDL_strdup("The pictures of the weapons screen are missing.\n\n"
                                 "Add the files of A-10 Cuba! again.");
    }
}

static void draw(Menu *m)
{
    Game *g = current(m);
    SDL_Renderer *r = m->renderer;
    m->nbuttons = 0;
    color(m, 48, 52, 48);
    SDL_RenderClear(r);
    panel(m, 10, 24, 124, 300, "Game");
    for (int i = 0; i < GAMES; ++i) {
        const Game *other = &m->games[i];
        float y = 28 + 32 * (float)i;
        row(m, 12, y, 120, other->label, i == m->game, !other->ready, DO_GAME, i);
        color(m, 120, 124, 120);
        text_draw(r, 17, y + 22, SMALL, FONT_PLAIN, other->ready ? "ready" : "needs files");
    }
    const bool replays = m->game == REPLAYS;
    panel(m, 144, 24, 180, 300, replays ? "Flight" : "Mission");
    int top = SDL_clamp(g->selected - MAX_MISSIONS / 2, 0, SDL_max(g->count - MAX_MISSIONS, 0));
    for (int i = top; i < g->count && i < top + MAX_MISSIONS; ++i) {
        const struct replay *flown = replays ? replays_get(i) : NULL;
        float y = 28 + (ROW + 2) * (float)(i - top);
        row(m, 146, y, 176, flown ? flown->title : g->titles[i], i == g->selected, false,
            DO_MISSION, i);
        if (flown) {
            char when[16];
            strftime(when, sizeof when, flown->kept ? "* %m-%d" : "%m-%d", localtime(&flown->when));
            color(m, 150, 160, 150);
            text_draw(r, 318 - text_width(SMALL, FONT_PLAIN, when), y + ROW / 2, SMALL, FONT_PLAIN,
                      when);
        }
    }
    bool ready = g->ready && m->games[0].ready;
    panel(m, 334, 24, 296, 300, m->failed ? "That did not work" : replays ? "Recorded flight"
          : ready ? "Briefing" : "What you need");
    if (m->picture && !m->failed) {
        SDL_FRect at = {338, 27, 0, 0};
        SDL_GetTextureSize(m->picture, &at.w, &at.h);
        SDL_RenderTexture(r, m->picture, NULL, &at);
        m->lines = 0;
    } else if (m->briefing) {
        if (m->failed) color(m, 255, 160, 130);
        else color(m, ready ? 140 : 240, ready ? 225 : 220, 140);
        m->lines = text_wrap(r, m->briefing, 342, 36, BRIEFING, TEXT, LINE, m->scroll, TEXT_ROWS);
        if (m->lines > TEXT_ROWS) {
            /* Where in the text this is. */
            float all = (float)m->lines, h = 292;
            SDL_FRect bar = {625, 28 + h * (float)m->scroll / all, 3, h * TEXT_ROWS / all};
            color(m, 110, 160, 110);
            SDL_RenderFillRect(r, &bar);
        }
    }
    push_button(m, 10, 124, "Add game file", !m->process, DO_ADD);
    if (replays) {
        const struct replay *flown = replays_get(g->selected);
        push_button(m, 144, 180, flown && flown->kept ? "Do not keep" : "Keep", can_fly(m), DO_WEAPONS);
        push_button(m, 334, 150, m->confirm ? "Delete: press again" : "Delete", can_fly(m), DO_PLAN);
        push_button(m, 494, 136, "Watch", can_fly(m), DO_FLY);
    } else {
        push_button(m, 144, 180, loadout_changed(theater(m), list_entry(m)) ? "Weapons (changed)"
                                                                            : "Weapons",
                    can_fly(m), DO_WEAPONS);
        push_button(m, 334, 150, "Edit flight paths", can_plan(m), DO_PLAN);
        push_button(m, 494, 136, "Fly", can_fly(m), DO_FLY);
    }
    if ((m->log[0] || m->process) && !m->failed) {
        color(m, 190, 220, 190);
        int lines = text_wrap(r, m->log, 0, 0, 620, SMALL, 10, 0, 0);
        text_wrap(r, m->log, 10, 365, 620, SMALL, 10, lines > 4 ? lines - 4 : 0, 4);
        if (m->process && !m->log[0]) {
            text_draw(r, 10, 366, SMALL, FONT_PLAIN, "Looking for game files...");
        }
    } else {
        color(m, 150, 154, 150);
        text_draw(r, 10, 370, SMALL, FONT_PLAIN, replays && m->pad ?
                  "D-pad: choose   A: watch   LB: keep   Y: delete   Start: menu" : replays ?
                  "Arrows: choose   Enter: watch   K: keep   Del: delete   Alt+M: menu   Esc: quit" :
                  m->pad ?
                  "D-pad: choose   A: fly   LB: weapons   Y: edit flight paths   X: add game file   "
                  "Right stick: scroll   Start: menu" :
                  "Arrows: choose   Enter: fly   W: weapons   E: edit flight paths   A: add game file   "
                  "Alt+M: menu   Esc: quit");
    }
}

/* Keep the selected flight or not, or delete it after asking. */
static void change_replay(Menu *m, bool delete)
{
    Game *g = current(m);
    const struct replay *r = replays_get(g->selected);
    if (!r) return;
    if (delete && !m->confirm) {
        m->confirm = true;
        return;
    }
    bool ok = delete ? replay_delete(g->selected) : replay_keep(g->selected, !r->kept);
    g->count = replays_count();
    g->selected = SDL_max(0, SDL_min(g->selected, g->count - 1));
    show_mission(m);
    if (ok) return;
    m->failed = true;
    SDL_free(m->briefing);
    m->briefing = SDL_strdup(SDL_GetError());
}

static void act(Menu *m, Action action, int arg)
{
    Game *g = current(m);
    if (m->game == REPLAYS && (action == DO_WEAPONS || action == DO_PLAN)) {
        if (can_fly(m)) change_replay(m, action == DO_PLAN);
        return;
    }
    switch (action) {
    case DO_NONE:
        return;
    case DO_GAME:
        m->game = (arg + GAMES) % GAMES;
        show_mission(m);
        return;
    case DO_MISSION:
        if (g->count) g->selected = SDL_clamp(arg, 0, g->count - 1);
        show_mission(m);
        return;
    case DO_ADD:
        if (!m->process) SDL_ShowOpenFileDialog(file_chosen, m, app.window, NULL, 0, NULL, false);
        return;
    case DO_WEAPONS:
        if (can_fly(m)) choose_weapons(m);
        return;
    case DO_PLAN:
    case DO_FLY:
        if (action == DO_PLAN ? can_plan(m) : can_fly(m)) {
            m->result = action;
            m->running = false;
        }
        return;
    }
}

static void scroll(Menu *m, int lines)
{
    m->scroll = SDL_max(0, SDL_min(m->scroll + lines, m->lines - TEXT_ROWS));
}

static void key_down(Menu *m, SDL_Keycode key)
{
    switch (key) {
    case SDLK_UP: act(m, DO_MISSION, current(m)->selected - 1); break;
    case SDLK_DOWN: act(m, DO_MISSION, current(m)->selected + 1); break;
    case SDLK_LEFT: act(m, DO_GAME, m->game - 1); break;
    case SDLK_RIGHT: act(m, DO_GAME, m->game + 1); break;
    case SDLK_PAGEUP: scroll(m, -10); break;
    case SDLK_PAGEDOWN: scroll(m, 10); break;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_SPACE: act(m, DO_FLY, 0); break;
    case SDLK_K:
        if (m->game == REPLAYS) act(m, DO_WEAPONS, 0);
        break;
    case SDLK_DELETE:
        if (m->game == REPLAYS) act(m, DO_PLAN, 0);
        break;
    case SDLK_W: act(m, DO_WEAPONS, 0); break;
    case SDLK_E: act(m, DO_PLAN, 0); break;
    case SDLK_A: act(m, DO_ADD, 0); break;
    case SDLK_ESCAPE: m->running = false; break;
    default: break;
    }
}

static void click(Menu *m, float x, float y, int clicks)
{
    SDL_FPoint at = {x, y};
    for (int i = 0; i < m->nbuttons; ++i) {
        Button b = m->buttons[i];
        if (SDL_PointInRectFloat(&at, &b.box)) {
            act(m, b.action, b.arg);
            if (b.action == DO_MISSION && clicks > 1) act(m, DO_FLY, 0);
            return;
        }
    }
}

static void handle(Menu *m, SDL_Event *e)
{
    SDL_ConvertEventToRenderCoordinates(m->renderer, e);
    if (e->type == m->file_event) {
        if (e->user.code) {
            start_import(m, e->user.data1);
            SDL_free(e->user.data1);
        } else {
            show_mission(m);
            m->failed = true;
            SDL_free(m->briefing);
            m->briefing = SDL_strdup("No file dialog is available here.\n\n"
                                     "Drop the file on this window instead.");
        }
        return;
    }
    switch (e->type) {
    case SDL_EVENT_QUIT: m->running = false; break;
    case SDL_EVENT_KEY_DOWN:
        m->pad = false;
        key_down(m, e->key.key);
        break;
    case SDL_EVENT_MOUSE_MOTION:
        m->mouse = true;
        m->mouse_x = e->motion.x;
        m->mouse_y = e->motion.y;
        break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE: m->mouse = false; break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (e->gaxis.axis == SDL_GAMEPAD_AXIS_RIGHTY)
            m->tilt = abs(e->gaxis.value) < 8000 ? 0 : (float)e->gaxis.value / 32767;
        break;
    case SDL_EVENT_MOUSE_WHEEL: scroll(m, e->wheel.y > 0 ? -3 : 3); break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (e->button.button == SDL_BUTTON_LEFT) {
            click(m, e->button.x, e->button.y, e->button.clicks);
        }
        break;
    case SDL_EVENT_DROP_FILE: start_import(m, e->drop.data); app.busy = true; break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        m->pad = true;
        m->mouse = false;
        switch (e->gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: key_down(m, SDLK_UP); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: key_down(m, SDLK_DOWN); break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: key_down(m, SDLK_LEFT); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: key_down(m, SDLK_RIGHT); break;
        case SDL_GAMEPAD_BUTTON_SOUTH: key_down(m, SDLK_RETURN); break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: key_down(m, SDLK_W); break;
        case SDL_GAMEPAD_BUTTON_NORTH: key_down(m, SDLK_E); break;
        case SDL_GAMEPAD_BUTTON_WEST: key_down(m, SDLK_A); break;
        case SDL_GAMEPAD_BUTTON_EAST: key_down(m, SDLK_ESCAPE); break;
        default: break;
        }
        break;
    default: break;
    }
}

int start_menu_run(const struct start_options *o, struct start_choice *choice)
{
    static Uint32 file_event;
    Menu m = {.running = true, .renderer = app.renderer, .data = o->data,
              .game_dir = o->game_dir, .ui_dir = o->ui_dir,
              .importer = o->importer, .find = o->find};
    bool missing = false;
    if (!file_event) file_event = SDL_RegisterEvents(1);
    m.file_event = file_event;
    for (int i = 1; choice->theater && i < ARENAS; ++i)
        if (!strcmp(names[i][0], choice->theater)) m.game = i;
    /* The arenas count on from the missions of A-10 Cuba!. */
    if (!from_mac(&m) && choice->mission) m.game = arena_of(choice->mission - 1) < 0 ? 0 : ARENAS;
    m.games[m.game].selected =
        SDL_max(choice->mission - 1 - (m.game == ARENAS ? ARENA_FIRST : 0), 0);
    SDL_ShowCursor();
    replays_refresh();
    if (choice->replay) {
        m.game = REPLAYS;
        m.games[REPLAYS].selected = SDL_max(replays_find(choice->replay), 0);
    }
    refresh(&m);
    if (o->message && o->message[0]) {
        m.failed = true;
        SDL_free(m.briefing);
        m.briefing = SDL_strdup(o->message);
    }
    for (int i = 0; i < GAMES; ++i) missing |= !m.games[i].ready;
    if (missing && o->search && *m.find) start_import(&m, NULL);
    while (m.running) {
        SDL_Event event;
        SDL_SetRenderLogicalPresentation(m.renderer, WIDTH, HEIGHT,
                                         SDL_LOGICAL_PRESENTATION_LETTERBOX);
        poll_import(&m);
        app.busy = m.process != NULL;
        while (m.running && app_hooks.poll(&event)) handle(&m, &event);
        m.scrolled += m.tilt * 0.3f;
        scroll(&m, (int)m.scrolled);
        m.scrolled -= (float)(int)m.scrolled;
        draw(&m);
        app_hooks.present(m.renderer);
    }
    app.busy = false;
    if (m.process) SDL_DestroyProcess(m.process);
    const struct replay *replay = m.game == REPLAYS ? replays_get(current(&m)->selected) : NULL;
    choice->replay = replay ? replay->path : NULL;
    choice->theater = from_mac(&m) ? current(&m)->name : NULL;
    choice->mission = current(&m)->selected + 1 + (m.game == ARENAS ? ARENA_FIRST : 0);
    choice->plan = m.result == DO_PLAN;
    SDL_free(m.briefing);
    SDL_DestroyTexture(m.picture);
    return m.result != DO_NONE;
}
