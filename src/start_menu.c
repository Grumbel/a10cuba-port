/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* Start window: choose a game and mission, and add the original game files.
   tools/a10import.py unpacks those; scripts/a10cuba.sh starts the choice. */
#include "ui_screens.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WIDTH = 640, HEIGHT = 400, GAMES = 4, MAX_MISSIONS = 16, TRAINING = 4,
       ROW = 14, TEXT_ROWS = 31, EXIT_CHOSEN = 10 };

typedef struct {
    const char *name, *label;
    bool ready;
    int count, selected;
    char titles[MAX_MISSIONS][40];
} Game;

typedef enum { DO_NONE, DO_GAME, DO_MISSION, DO_ADD, DO_PLAN, DO_FLY } Action;

typedef struct {
    SDL_FRect box;
    Action action;
    int arg;
} Button;

typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    const char *data, *importer;
    char **find;            /* folders to look for games in, null-terminated */
    Game games[GAMES];
    int game, scroll, lines;
    char *briefing;         /* text, or null if there is a picture */
    SDL_Texture *picture;
    Button buttons[64];
    int nbuttons;
    float mouse_x, mouse_y;
    SDL_Process *process;   /* a running import */
    char log[2048];
    bool failed;
    Uint32 file_event;
    bool running;
    Action result;
} Menu;

static const char *const cuba_titles[MAX_MISSIONS] = {
    "Training: Takeoff", "Training: Landing", "Training: Air-Ground", "Training: Air-Air",
    "1 Airstrike", "2 Blockade", "3 The Breech", "4 No Brainer", "5 Drop Zone",
    "6 Smoke 'em", "7 Bridge Buster", "8 The Red Eye", "9 Out'a Business", "10 Deep Six",
    "11 Wreckin' Reactor", "12 Canyon Run"};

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

static char *load_text(const Menu *m, const char *game, const char *file)
{
    char path[4096];
    snprintf(path, sizeof path, "%s/theaters/%s/%s", m->data, game, file);
    return SDL_LoadFile(path, NULL);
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
    if (m->failed) {
        m->failed = false;
        m->log[0] = 0;
    }
    if (!g->ready || !m->games[0].ready) {
        SDL_asprintf(&m->briefing, "%s%s", m->game && !g->ready ? need_mac : need_cuba,
                     m->game && !g->ready && !m->games[0].ready ? need_both : "");
    } else if (m->game == 0) {
        snprintf(name, sizeof name, "%s/ui/bmp/MISDESC%d.bmp", m->data, g->selected);
        SDL_Surface *surface = SDL_LoadBMP(name);
        if (surface) {
            m->picture = SDL_CreateTextureFromSurface(m->renderer, surface);
            SDL_DestroySurface(surface);
        }
        if (m->picture) SDL_SetTextureScaleMode(m->picture, SDL_SCALEMODE_NEAREST);
        else m->briefing = SDL_strdup(g->titles[g->selected]);
    } else {
        char file[24];
        snprintf(file, sizeof file, "briefing%d.txt", g->selected + 1);
        m->briefing = load_text(m, g->name, file);
        if (!m->briefing) m->briefing = SDL_strdup("This mission has no briefing.");
    }
}

/* See which games are there. */
static void refresh(Menu *m)
{
    static const char *const names[GAMES][2] = {
        {"cuba", "A-10 Cuba!"}, {"germany", "Germany"}, {"redflag", "Red Flag"},
        {"quickstart", "Quick Start"}};
    char path[4096];
    for (int i = 0; i < GAMES; ++i) {
        Game *g = &m->games[i];
        g->name = names[i][0];
        g->label = names[i][1];
        g->count = 0;
        if (i == 0) {
            snprintf(path, sizeof path, "%s/game/A10Cuba.exe", m->data);
            g->ready = SDL_GetPathInfo(path, NULL);
            for (; g->ready && g->count < MAX_MISSIONS; ++g->count) {
                snprintf(g->titles[g->count], sizeof g->titles[0], "%s", cuba_titles[g->count]);
            }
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
        for (char **f = m->find; *f && n < 23; ++f) args[n++] = *f;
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
    SDL_Event event = {.type = m->file_event};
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

static void row(Menu *m, float x, float y, float w, const char *label, bool selected, bool dim,
                Action action, int arg)
{
    SDL_FRect box = {x, y, w, ROW};
    if (selected) {
        color(m, 30, 90, 30);
        SDL_RenderFillRect(m->renderer, &box);
    }
    color(m, dim ? 120 : 0, dim ? 120 : 210, dim ? 120 : 0);
    if (selected) color(m, 230, 255, 230);
    SDL_RenderDebugText(m->renderer, x + 4, y + 3, label);
    add_button(m, box, action, arg);
}

static void push_button(Menu *m, float x, float w, const char *label, bool enabled, Action action)
{
    SDL_FRect box = {x, 336, w, 22};
    SDL_FPoint at = {m->mouse_x, m->mouse_y};
    bool hot = enabled && SDL_PointInRectFloat(&at, &box);
    color(m, hot ? 90 : 62, hot ? 94 : 66, hot ? 90 : 62);
    SDL_RenderFillRect(m->renderer, &box);
    color(m, 130, 134, 130);
    SDL_RenderRect(m->renderer, &box);
    color(m, enabled ? 240 : 110, enabled ? 240 : 110, enabled ? 240 : 110);
    SDL_RenderDebugText(m->renderer, x + (w - 8 * (float)strlen(label)) / 2, 343, label);
    if (enabled) add_button(m, box, action, 0);
}

static void panel(Menu *m, float x, float y, float w, float h, const char *title)
{
    SDL_FRect box = {x, y, w, h};
    color(m, 210, 214, 210);
    SDL_RenderDebugText(m->renderer, x, y - 12, title);
    color(m, 0, 0, 0);
    SDL_RenderFillRect(m->renderer, &box);
    color(m, 110, 114, 110);
    SDL_RenderRect(m->renderer, &box);
}

static bool can_fly(Menu *m)
{
    return !m->process && m->games[0].ready && current(m)->ready;
}

static bool can_plan(Menu *m)
{
    return can_fly(m) && (m->game || current(m)->selected >= TRAINING);
}

static void draw(Menu *m)
{
    Game *g = current(m);
    SDL_Renderer *r = m->renderer;
    m->nbuttons = 0;
    color(m, 48, 52, 48);
    SDL_RenderClear(r);
    panel(m, 10, 24, 124, 300, "GAME");
    for (int i = 0; i < GAMES; ++i) {
        const Game *other = &m->games[i];
        float y = 28 + 32 * (float)i;
        row(m, 12, y, 120, other->label, i == m->game, !other->ready, DO_GAME, i);
        color(m, 120, 124, 120);
        SDL_RenderDebugText(r, 16, y + 17, other->ready ? "ready" : "needs files");
    }
    panel(m, 144, 24, 180, 300, "MISSION");
    for (int i = 0; i < g->count; ++i) {
        row(m, 146, 28 + (ROW + 4) * (float)i, 176, g->titles[i], i == g->selected, false,
            DO_MISSION, i);
    }
    bool ready = g->ready && m->games[0].ready;
    panel(m, 334, 24, 296, 300, m->failed ? "THAT DID NOT WORK" : ready ? "BRIEFING"
          : "WHAT YOU NEED");
    if (m->picture && !m->failed) {
        SDL_FRect at = {338, 27, 0, 0};
        SDL_GetTextureSize(m->picture, &at.w, &at.h);
        SDL_RenderTexture(r, m->picture, NULL, &at);
        m->lines = 0;
    } else if (m->briefing) {
        if (m->failed) color(m, 255, 160, 130);
        else color(m, ready ? 0 : 240, ready ? 210 : 220, ready ? 0 : 140);
        m->lines = ui_wrap_text(r, m->briefing, 340, 30, 35, m->scroll, TEXT_ROWS);
        if (m->lines > m->scroll + TEXT_ROWS) {
            color(m, 240, 240, 240);
            SDL_RenderDebugText(r, 574, 314, "more v");
        }
    }
    push_button(m, 10, 124, "Add game file", !m->process, DO_ADD);
    push_button(m, 334, 150, "Edit flight paths", can_plan(m), DO_PLAN);
    push_button(m, 494, 136, "Fly", can_fly(m), DO_FLY);
    if ((m->log[0] || m->process) && !m->failed) {
        color(m, 190, 220, 190);
        int lines = ui_wrap_text(r, m->log, 0, 0, 77, 0, 0);
        ui_wrap_text(r, m->log, 10, 363, 77, lines > 4 ? lines - 4 : 0, 4);
        if (m->process && !m->log[0]) {
            SDL_RenderDebugText(r, 10, 363, "Looking for game files...");
        }
    } else {
        color(m, 150, 154, 150);
        SDL_RenderDebugText(r, 10, 363, "Arrow keys choose, Enter flies, E edits the flight "
                            "paths, Esc quits.");
    }
    SDL_RenderPresent(r);
}

static void act(Menu *m, Action action, int arg)
{
    Game *g = current(m);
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
        if (!m->process) SDL_ShowOpenFileDialog(file_chosen, m, m->window, NULL, 0, NULL, false);
        return;
    case DO_PLAN:
    case DO_FLY:
        if (action == DO_FLY ? can_fly(m) : can_plan(m)) {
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
    case SDL_EVENT_KEY_DOWN: key_down(m, e->key.key); break;
    case SDL_EVENT_MOUSE_MOTION: m->mouse_x = e->motion.x; m->mouse_y = e->motion.y; break;
    case SDL_EVENT_MOUSE_WHEEL: scroll(m, e->wheel.y > 0 ? -3 : 3); break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (e->button.button == SDL_BUTTON_LEFT) {
            click(m, e->button.x, e->button.y, e->button.clicks);
        }
        break;
    case SDL_EVENT_DROP_FILE: start_import(m, e->drop.data); break;
    case SDL_EVENT_GAMEPAD_ADDED: SDL_OpenGamepad(e->gdevice.which); break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        switch (e->gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: key_down(m, SDLK_UP); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: key_down(m, SDLK_DOWN); break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: key_down(m, SDLK_LEFT); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: key_down(m, SDLK_RIGHT); break;
        case SDL_GAMEPAD_BUTTON_SOUTH: key_down(m, SDLK_RETURN); break;
        case SDL_GAMEPAD_BUTTON_EAST: key_down(m, SDLK_ESCAPE); break;
        default: break;
        }
        break;
    default: break;
    }
}

/* Scripted input for tests: key NAME, click X Y, drop PATH, wait (for a
   running import). One per line. */
static int replay(Menu *m, const char *file)
{
    char *script = SDL_LoadFile(file, NULL), *save = NULL;
    if (!script) return -1;
    for (char *line = SDL_strtok_r(script, "\n", &save); line && m->running;
         line = SDL_strtok_r(NULL, "\n", &save)) {
        float x, y;
        draw(m);
        if (!strncmp(line, "key ", 4)) {
            key_down(m, SDL_GetKeyFromName(line + 4));
        } else if (sscanf(line, "click %f %f", &x, &y) == 2) {
            click(m, x, y, 1);
        } else if (!strncmp(line, "drop ", 5)) {
            start_import(m, line + 5);
        } else if (!strcmp(line, "wait")) {
            while (m->process) {
                poll_import(m);
                SDL_Delay(5);
            }
        } else {
            fprintf(stderr, "bad input: %s\n", line);
            SDL_free(script);
            return -1;
        }
    }
    SDL_free(script);
    return 0;
}

static bool snapshot(Menu *m, const char *path)
{
    draw(m);
    SDL_Surface *shot = SDL_RenderReadPixels(m->renderer, NULL);
    bool ok = shot && SDL_SaveBMP(shot, path);
    SDL_DestroySurface(shot);
    return ok;
}

static void usage(const char *name)
{
    printf("Usage: %s --data DIR --choice FILE [OPTIONS] [-- FOLDER...]\n"
           "Choose a mission of A-10 Cuba! or A-10 Attack!. Normally started by a10cuba.\n"
           "  --data DIR       unpacked games\n"
           "  --choice FILE    receives the game, mission number and fly or plan\n"
           "  --importer FILE  a10import.py, to add game files\n"
           "  --fullscreen     fill the desktop\n"
           "  --input FILE     scripted input for tests\n"
           "  --snapshot FILE  save a BMP and exit\n"
           "FOLDERs are searched for game files if some are missing.\n"
           "Exits with status %d when a mission was chosen.\n", name, EXIT_CHOSEN);
}

int main(int argc, char **argv)
{
    static char *none[] = {NULL};
    Menu m = {.running = true, .find = none};
    const char *choice = NULL, *input = NULL, *shot = NULL;
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE;
    int status = 0;
    for (int i = 1; i < argc; ++i) {
        bool next = i + 1 < argc;
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage(argv[0]);
            return 0;
        } else if (!strcmp(argv[i], "--")) {
            m.find = argv + i + 1;
            break;
        } else if (!strcmp(argv[i], "--fullscreen")) flags |= SDL_WINDOW_FULLSCREEN;
        else if (next && !strcmp(argv[i], "--data")) m.data = argv[++i];
        else if (next && !strcmp(argv[i], "--choice")) choice = argv[++i];
        else if (next && !strcmp(argv[i], "--importer")) m.importer = argv[++i];
        else if (next && !strcmp(argv[i], "--input")) input = argv[++i];
        else if (next && !strcmp(argv[i], "--snapshot")) shot = argv[++i];
        else {
            fprintf(stderr, "Unknown option or missing value: %s\n", argv[i]);
            return 2;
        }
    }
    if (!m.data || !choice) {
        usage(argv[0]);
        return 2;
    }
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "Cannot open the start window: %s\n", SDL_GetError());
        return 1;
    }
    m.window = SDL_CreateWindow("A-10 Cuba!", WIDTH * 2, HEIGHT * 2, flags);
    m.renderer = m.window ? SDL_CreateRenderer(m.window, NULL) : NULL;
    if (!m.renderer) {
        fprintf(stderr, "Cannot open the start window: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(m.renderer, 1);
    SDL_SetRenderLogicalPresentation(m.renderer, WIDTH, HEIGHT,
                                     SDL_LOGICAL_PRESENTATION_LETTERBOX);
    m.file_event = SDL_RegisterEvents(1);
    refresh(&m);
    bool missing = false;
    for (int i = 0; i < GAMES; ++i) missing |= !m.games[i].ready;
    if (missing && *m.find) start_import(&m, NULL);
    if (input && replay(&m, input) < 0) status = 1;
    if (shot) {
        status = snapshot(&m, shot) ? status : 1;
        m.running = false;
    }
    while (m.running && !input) {
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, m.process ? 30 : 200)) {
            do handle(&m, &event); while (SDL_PollEvent(&event));
        }
        poll_import(&m);
        draw(&m);
    }
    if (m.process) SDL_DestroyProcess(m.process);
    if (m.result != DO_NONE && !status) {
        FILE *out = fopen(choice, "w");
        if (!out || fprintf(out, "%s %d %s\n", current(&m)->name, current(&m)->selected + 1,
                            m.result == DO_PLAN ? "plan" : "fly") < 0 || fclose(out)) {
            perror(choice);
            status = 1;
        } else {
            status = EXIT_CHOSEN;
        }
    }
    SDL_Quit();
    return status;
}
