/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "ui_screens.h"

#include "ui_layout.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TEXTURES 96

const char *ui_snapshot_path;
int (*ui_frame_hook)(SDL_Renderer *renderer);
const char *ui_theater_dir;

static void present(SDL_Renderer *renderer)
{
    if (ui_frame_hook && !ui_frame_hook(renderer)) {
        fprintf(stderr, "Dialog display: %s\n", SDL_GetError());
        SDL_Event quit = {.type = SDL_EVENT_QUIT};
        SDL_PushEvent(&quit);
    }
    SDL_RenderPresent(renderer);
    if (!ui_frame_hook) SDL_Delay(15);
}

struct ui_assets {
    SDL_Renderer *renderer;
    const char *dir;
    char names[MAX_TEXTURES][32];
    SDL_Texture *textures[MAX_TEXTURES];
    int count;
};

static SDL_Texture *asset(struct ui_assets *a, const char *name)
{
    char path[4096];
    SDL_Surface *surface;
    int i;
    for (i = 0; i < a->count; i++) {
        if (!strcmp(a->names[i], name)) {
            return a->textures[i];
        }
    }
    if (a->count >= MAX_TEXTURES) {
        return NULL;
    }
    snprintf(path, sizeof path, "%s/bmp/%s.bmp", a->dir, name);
    surface = SDL_LoadBMP(path);
    a->textures[a->count] = NULL;
    if (surface) {
        a->textures[a->count] = SDL_CreateTextureFromSurface(a->renderer, surface);
        SDL_DestroySurface(surface);
    }
    if (a->textures[a->count]) {
        SDL_SetTextureScaleMode(a->textures[a->count], SDL_SCALEMODE_NEAREST);
    }
    snprintf(a->names[a->count], sizeof a->names[0], "%s", name);
    return a->textures[a->count++];
}

static void draw(struct ui_assets *a, const char *name, int x, int y)
{
    SDL_Texture *t = asset(a, name);
    SDL_FRect dst = {(float)x, (float)y, 0, 0};
    if (t) {
        SDL_GetTextureSize(t, &dst.w, &dst.h);
        SDL_RenderTexture(a->renderer, t, NULL, &dst);
    }
}

static void draw_row(struct ui_assets *a, const char *strip, int index, int x, int y)
{
    SDL_Texture *t = asset(a, strip);
    SDL_FRect src = {(float)(index * UI_LIST_ROW_W), 0, UI_LIST_ROW_W, UI_LIST_ROW_H};
    SDL_FRect dst = {(float)x, (float)y, UI_LIST_ROW_W, UI_LIST_ROW_H};
    if (t) {
        SDL_RenderTexture(a->renderer, t, &src, &dst);
    }
}

static void free_assets(struct ui_assets *a)
{
    int i;
    for (i = 0; i < a->count; i++) {
        if (a->textures[i]) {
            SDL_DestroyTexture(a->textures[i]);
        }
    }
}

/* A text file of the theater, for as long as it stays the same one. */
static const char *theater_text(const char *file)
{
    static char loaded[4096], *text;
    char path[4096];
    snprintf(path, sizeof path, "%s/%s", ui_theater_dir, file);
    if (!text || strcmp(path, loaded)) {
        SDL_free(text);
        text = SDL_LoadFile(path, NULL);
        if (!text) text = SDL_strdup("");
        snprintf(loaded, sizeof loaded, "%s", path);
    }
    return text;
}

/* Title of a mission list entry, or null for Cuba's own. */
static const char *theater_title(int index)
{
    static char titles[16][40];
    static int count = -1;
    if (count < 0) {
        const char *p = ui_theater_dir ? theater_text("titles.txt") : "";
        for (count = 0; *p && count < 12; ++count) {
            size_t n = strcspn(p, "\n");
            snprintf(titles[count], sizeof titles[0], "%.*s", (int)n, p);
            p += n + (p[n] == '\n');
        }
    }
    index -= UI_TRAINING_COUNT;
    return index >= 0 && index < count ? titles[index] : NULL;
}

int ui_wrap_text(SDL_Renderer *r, const char *p, float x, float y, int columns,
                 int first, int rows)
{
    char line[128];
    int n = 0;
    if (columns > (int)sizeof line / 2) columns = (int)sizeof line / 2;
    while (*p) {
        const char *end = p, *stop = NULL;
        int width = 0;
        while (*end && *end != '\n' && width < columns) {
            if (*end == ' ') stop = end;
            do ++end; while ((*end & 0xc0) == 0x80);    /* UTF-8 */
            ++width;
        }
        if (*end && *end != '\n' && *end != ' ' && stop && stop > p) end = stop;
        if (n >= first && n < first + rows) {
            snprintf(line, sizeof line, "%.*s", (int)(end - p), p);
            SDL_RenderDebugText(r, x, y + 9 * (float)(n - first), line);
        }
        ++n;
        p = end;
        if (*p == ' ') ++p;
        if (*p == '\n') ++p;
    }
    return n;
}

/* Button name stems per mission-list button (bitmap NAME + U/F/D). */
static const char *const button_stem[UI_BTN_COUNT] = {
    "MISWEAPONS", "MISMAP", "MISCANCEL", "MISOK"
};

static void draw_button(struct ui_assets *a, const char *stem, char state,
                        const struct ui_rect *r)
{
    char name[40];
    snprintf(name, sizeof name, "%s%c", stem, state);
    draw(a, name, r->x, r->y);
}

/* Full-size mission map with an OK button (returns 0 on quit). */
static int map_screen(struct ui_assets *a, int index)
{
    int pressed = 0, hover = 0;
    for (;;) {
        SDL_Event e;
        char name[16];
        while (SDL_PollEvent(&e)) {
            float x, y;
            if (e.type == SDL_EVENT_QUIT) {
                SDL_PushEvent(&e);
                return 0;
            }
            if (e.type == SDL_EVENT_KEY_DOWN &&
                (e.key.key == SDLK_ESCAPE || e.key.key == SDLK_RETURN ||
                 e.key.key == SDLK_KP_ENTER)) {
                return 1;
            }
            if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN &&
                (e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH ||
                 e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST)) {
                return 1;
            }
            if (e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                x = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.x : e.button.x;
                y = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.y : e.button.y;
                SDL_RenderCoordinatesFromWindow(a->renderer, x, y, &x, &y);
                hover = ui_point_in(&ui_map_ok, (int)x, (int)y);
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && hover) {
                    pressed = 1;
                } else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                    if (pressed && hover) {
                        return 1;
                    }
                    pressed = 0;
                }
            }
        }
        SDL_RenderClear(a->renderer);
        draw(a, "144", 0, 0);
        snprintf(name, sizeof name, "MISMAP%d", index);
        draw(a, name, ui_map_view.x, ui_map_view.y);
        draw_button(a, "MAPOK", pressed && hover ? 'D' : 'F', &ui_map_ok);
        present(a->renderer);
    }
}

int ui_mission_screen(SDL_Renderer *renderer, const char *ui_dir, int initial,
                      int *value)
{
    struct ui_assets a = {0};
    struct ui_mission_state st = {0, 0, 0};
    int hover = UI_BTN_NONE, pressed = UI_BTN_NONE, kbd_focus = UI_BTN_OK;
    int result = 0, running = 1;
    a.renderer = renderer;
    a.dir = ui_dir;
    if (!asset(&a, "142") || !asset(&a, "MISLISTDS")) {
        free_assets(&a);
        return -1;
    }
    if (theater_title(UI_TRAINING_COUNT)) {
        for (st.count = UI_TRAINING_COUNT; theater_title(st.count); ++st.count) {}
    }
    ui_mission_select(&st, initial);
    *value = -1;
    while (running) {
        SDL_Event e;
        int row;
        char name[16];
        while (SDL_PollEvent(&e)) {
            float x = 0, y = 0;
            int mouse = 0, button;
            switch (e.type) {
            case SDL_EVENT_QUIT:
                SDL_PushEvent(&e);
                result = 0; running = 0;
                break;
            case SDL_EVENT_KEY_DOWN:
                switch (e.key.key) {
                case SDLK_UP: ui_mission_move(&st, -1); break;
                case SDLK_DOWN: ui_mission_move(&st, 1); break;
                case SDLK_PAGEUP: ui_mission_move(&st, -UI_LIST_ROWS); break;
                case SDLK_PAGEDOWN: ui_mission_move(&st, UI_LIST_ROWS); break;
                case SDLK_HOME: ui_mission_select(&st, 0); break;
                case SDLK_END: ui_mission_select(&st, st.count ? st.count - 1 : UI_MISSION_COUNT - 1); break;
                case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE:
                    *value = st.selected; result = 1; running = 0; break;
                case SDLK_ESCAPE:
                    *value = -1; result = 1; running = 0; break;
                case SDLK_W:
                    *value = 0x100 | st.selected; result = 1; running = 0; break;
                case SDLK_M:
                    if (!theater_title(st.selected) && !map_screen(&a, st.selected)) { result = 0; running = 0; }
                    break;
                default: break;
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                switch (e.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_DPAD_UP: ui_mission_move(&st, -1); break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN: ui_mission_move(&st, 1); break;
                case SDL_GAMEPAD_BUTTON_SOUTH:
                    *value = st.selected; result = 1; running = 0; break;
                case SDL_GAMEPAD_BUTTON_EAST:
                    *value = -1; result = 1; running = 0; break;
                case SDL_GAMEPAD_BUTTON_NORTH:
                    *value = 0x100 | st.selected; result = 1; running = 0; break;
                case SDL_GAMEPAD_BUTTON_WEST:
                    if (!theater_title(st.selected) && !map_screen(&a, st.selected)) { result = 0; running = 0; }
                    break;
                default: break;
                }
                break;
            case SDL_EVENT_MOUSE_WHEEL:
                ui_mission_move(&st, e.wheel.y > 0 ? -1 : 1);
                break;
            case SDL_EVENT_MOUSE_MOTION:
                x = e.motion.x; y = e.motion.y; mouse = 1;
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
                x = e.button.x; y = e.button.y; mouse = 2 + (e.type == SDL_EVENT_MOUSE_BUTTON_UP);
                break;
            default: break;
            }
            if (!mouse) {
                continue;
            }
            SDL_RenderCoordinatesFromWindow(renderer, x, y, &x, &y);
            button = ui_mission_button_at((int)x, (int)y);
            hover = button;
            if (mouse == 2) {
                row = ui_mission_row_at(&st, (int)x, (int)y);
                if (row >= 0) {
                    ui_mission_select(&st, row);
                }
                pressed = button;
            } else if (mouse == 3) {
                if (pressed != UI_BTN_NONE && pressed == button) {
                    if (button == UI_BTN_OK) {
                        *value = st.selected; result = 1; running = 0;
                    } else if (button == UI_BTN_CANCEL) {
                        *value = -1; result = 1; running = 0;
                    } else if (button == UI_BTN_MAP) {
                        if (!theater_title(st.selected) && !map_screen(&a, st.selected)) { result = 0; running = 0; }
                    } else if (button == UI_BTN_WEAPONS) {
                        *value = 0x100 | st.selected; result = 1; running = 0;
                    }
                }
                pressed = UI_BTN_NONE;
            }
        }
        SDL_RenderClear(renderer);
        draw(&a, "142", 0, 0);
        for (row = 0; row < UI_LIST_ROWS && st.top + row < (st.count ? st.count : UI_MISSION_COUNT); row++) {
            int index = st.top + row;
            const char *title = theater_title(index);
            if (title) {
                SDL_FRect line = {(float)ui_mission_list.x,
                                  (float)(ui_mission_list.y + row * UI_LIST_ROW_H),
                                  UI_LIST_ROW_W, UI_LIST_ROW_H};
                SDL_SetRenderDrawColor(renderer, 0, 170, 0, 255);
                if (index == st.selected) {
                    SDL_RenderFillRect(renderer, &line);
                    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
                }
                SDL_RenderDebugText(renderer, line.x + 4, line.y + 5, title);
                SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
                continue;
            }
            draw_row(&a, index == st.selected ? "MISLISTSELDS" : "MISLISTDS", index,
                     ui_mission_list.x, ui_mission_list.y + row * UI_LIST_ROW_H);
        }
        if (theater_title(st.selected)) {
            char file[24];
            snprintf(file, sizeof file, "briefing%d.txt", st.selected - UI_TRAINING_COUNT + 1);
            SDL_SetRenderDrawColor(renderer, 0, 200, 0, 255);
            ui_wrap_text(renderer, theater_text(file), (float)ui_mission_briefing.x + 4,
                         (float)ui_mission_briefing.y + 4, 34, 0, 32);
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        } else {
            snprintf(name, sizeof name, "MISDESC%d", st.selected);
            draw(&a, name, ui_mission_briefing.x, ui_mission_briefing.y);
            draw(&a, st.selected < UI_TRAINING_COUNT ? "MISSMLTRAINMAP1" : "MISSMLMAP1",
                 ui_mission_preview.x, ui_mission_preview.y);
        }
        for (row = 0; row < UI_BTN_COUNT; row++) {
            char state = pressed == row && hover == row ? 'D'
                       : (hover == row || (hover == UI_BTN_NONE && kbd_focus == row)) ? 'F' : 'U';
            draw_button(&a, button_stem[row], state, &ui_mission_buttons[row]);
        }
        if (ui_snapshot_path) {
            SDL_Surface *shot = SDL_RenderReadPixels(renderer, NULL);
            if (shot) {
                SDL_SaveBMP(shot, ui_snapshot_path);
                SDL_DestroySurface(shot);
            }
            *value = st.selected; result = 1; running = 0;
        }
        present(renderer);
    }
    free_assets(&a);
    return result;
}

int ui_weapons_default(const char *game_dir, int mission, int sel[UI_STATIONS],
                       int *fuel)
{
    char path[4096], prefix[32];
    unsigned char buf[64];
    DIR *dir;
    struct dirent *de;
    FILE *f;
    size_t n;
    int i;
    for (i = 0; i < UI_STATIONS; i++) {
        sel[i] = 0;
    }
    *fuel = 0;
    snprintf(path, sizeof path, "%s/LoadOuts/Default.lod", game_dir);
    if (mission >= UI_TRAINING_COUNT) {         /* DefaultNNName.lod */
        snprintf(prefix, sizeof prefix, "Default%02d", mission - UI_TRAINING_COUNT + 1);
        snprintf(path, sizeof path, "%s/LoadOuts", game_dir);
        dir = opendir(path);
        path[0] = 0;
        while (dir && (de = readdir(dir))) {
            if (!strncmp(de->d_name, prefix, strlen(prefix))) {
                snprintf(path, sizeof path, "%s/LoadOuts/%s", game_dir, de->d_name);
                break;
            }
        }
        if (dir) {
            closedir(dir);
        }
    }
    f = path[0] ? fopen(path, "rb") : NULL;
    if (!f) {
        return -1;
    }
    n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    return ui_lod_parse(buf, (int)n, sel, fuel);
}

static void weapons_draw(struct ui_assets *a, const int sel[UI_STATIONS], int focus,
                         int fuel, int hover, int pressed)
{
    static const char *const stem[UI_WBTN_COUNT] = {
        "WEPDEFLOAD", "WEPUNLOAD", "WEPCANCEL", "WEPOK"
    };
    int i, id;
    SDL_Texture *t;
    SDL_FRect src, dst;
    SDL_RenderClear(a->renderer);
    draw(a, "140", 0, 0);
    for (i = 0; i < UI_STATIONS; i++) {
        char name[24];
        int type = ui_station_type(i);
        snprintf(name, sizeof name, "WEPSTA%d%sDS", type, i == focus ? "SEL" : "");
        t = asset(a, name);
        if (t) {
            src = (SDL_FRect){(float)(sel[i] * UI_WEAPON_ENTRY_W), 0,
                              UI_WEAPON_ENTRY_W, UI_WEAPON_ENTRY_H};
            dst = (SDL_FRect){(float)(ui_weapons_stations.x + 1),
                              (float)(ui_weapons_stations.y + i * UI_STATION_ROW_H + 2),
                              UI_WEAPON_ENTRY_W, UI_WEAPON_ENTRY_H};
            SDL_RenderTexture(a->renderer, t, &src, &dst);
        }
    }
    id = ui_type_weapon(ui_station_type(focus), sel[focus]);
    t = asset(a, "WEPDESCDS");
    if (t) {
        src = (SDL_FRect){(float)(id * UI_WEAPON_W), 0, UI_WEAPON_W, 277};
        dst = (SDL_FRect){(float)ui_weapons_desc.x, (float)ui_weapons_desc.y,
                          UI_WEAPON_W, 277};
        SDL_RenderTexture(a->renderer, t, &src, &dst);
    }
    draw(a, "WEPFUELBAREMPTY", ui_weapons_fuel.x, ui_weapons_fuel.y);
    t = asset(a, "WEPFUELBARFULL");
    if (t) {
        float w = 13.0f + (float)fuel * 198.0f / 10000.0f;
        src = (SDL_FRect){0, 0, w, 30};
        dst = (SDL_FRect){(float)ui_weapons_fuel.x, (float)ui_weapons_fuel.y, w, 30};
        SDL_RenderTexture(a->renderer, t, &src, &dst);
    }
    for (i = 0; i < UI_WBTN_COUNT; i++) {
        char name[40];
        char state = pressed == i && hover == i ? 'D' : hover == i ? 'F' : 'U';
        snprintf(name, sizeof name, "%s%c", stem[i], state);
        draw(a, name, ui_weapons_buttons[i].x, ui_weapons_buttons[i].y);
    }
}

int ui_weapons_screen(SDL_Renderer *renderer, const char *ui_dir,
                      const char *game_dir, int mission, int sel[UI_STATIONS],
                      int *fuel, int *accepted)
{
    struct ui_assets a = {0};
    int focus = 0, hover = UI_WBTN_NONE, pressed = UI_WBTN_NONE;
    int result = 0, running = 1, i;
    a.renderer = renderer;
    a.dir = ui_dir;
    if (!asset(&a, "140") || !asset(&a, "WEPDESCDS")) {
        free_assets(&a);
        return -1;
    }
    *accepted = 0;
    while (running) {
        SDL_Event e;
        int act = -1;               /* button activated this frame */
        while (SDL_PollEvent(&e)) {
            float x, y;
            int row;
            switch (e.type) {
            case SDL_EVENT_QUIT:
                SDL_PushEvent(&e);
                result = 0; running = 0;
                break;
            case SDL_EVENT_KEY_DOWN:
                switch (e.key.key) {
                case SDLK_UP: focus = (focus + UI_STATIONS - 1) % UI_STATIONS; break;
                case SDLK_DOWN: focus = (focus + 1) % UI_STATIONS; break;
                case SDLK_LEFT: sel[focus] = ui_station_step(focus, sel[focus], -1); break;
                case SDLK_RIGHT: sel[focus] = ui_station_step(focus, sel[focus], 1); break;
                case SDLK_D: act = UI_WBTN_DEFAULT; break;
                case SDLK_U: act = UI_WBTN_UNLOAD; break;
                case SDLK_RETURN: case SDLK_KP_ENTER: act = UI_WBTN_OK; break;
                case SDLK_ESCAPE: act = UI_WBTN_CANCEL; break;
                default: break;
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                switch (e.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_DPAD_UP: focus = (focus + UI_STATIONS - 1) % UI_STATIONS; break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN: focus = (focus + 1) % UI_STATIONS; break;
                case SDL_GAMEPAD_BUTTON_DPAD_LEFT: sel[focus] = ui_station_step(focus, sel[focus], -1); break;
                case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: sel[focus] = ui_station_step(focus, sel[focus], 1); break;
                case SDL_GAMEPAD_BUTTON_SOUTH: act = UI_WBTN_OK; break;
                case SDL_GAMEPAD_BUTTON_EAST: act = UI_WBTN_CANCEL; break;
                case SDL_GAMEPAD_BUTTON_WEST: act = UI_WBTN_DEFAULT; break;
                case SDL_GAMEPAD_BUTTON_NORTH: act = UI_WBTN_UNLOAD; break;
                default: break;
                }
                break;
            case SDL_EVENT_MOUSE_WHEEL:
                sel[focus] = ui_station_step(focus, sel[focus], e.wheel.y > 0 ? -1 : 1);
                break;
            case SDL_EVENT_MOUSE_MOTION:
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
                x = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.x : e.button.x;
                y = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.y : e.button.y;
                SDL_RenderCoordinatesFromWindow(renderer, x, y, &x, &y);
                hover = ui_weapons_button_at((int)x, (int)y);
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                    pressed = hover;
                    row = ui_station_at((int)x, (int)y);
                    if (row >= 0) {     /* left: next weapon, right: previous */
                        focus = row;
                        sel[row] = ui_station_step(row, sel[row],
                                                   e.button.button == SDL_BUTTON_RIGHT ? -1 : 1);
                    }
                } else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                    if (pressed != UI_WBTN_NONE && pressed == hover) {
                        act = hover;
                    }
                    pressed = UI_WBTN_NONE;
                }
                break;
            default: break;
            }
        }
        if (act == UI_WBTN_DEFAULT) {
            ui_weapons_default(game_dir, mission, sel, fuel);
        } else if (act == UI_WBTN_UNLOAD) {
            for (i = 0; i < UI_STATIONS; i++) {
                sel[i] = 0;
            }
        } else if (act == UI_WBTN_OK || act == UI_WBTN_CANCEL) {
            *accepted = act == UI_WBTN_OK;
            result = 1; running = 0;
        }
        weapons_draw(&a, sel, focus, *fuel, hover, pressed);
        if (ui_snapshot_path) {
            SDL_Surface *shot = SDL_RenderReadPixels(renderer, NULL);
            if (shot) {
                SDL_SaveBMP(shot, ui_snapshot_path);
                SDL_DestroySurface(shot);
            }
            result = 1; running = 0;
        }
        present(renderer);
    }
    free_assets(&a);
    return result;
}

/* ---- in-flight map (Esc) ---------------------------------------------------- */

static const char *const pause_stem[UI_PBTN_COUNT] = {"MAPRELOAD", "ENDMISSION", "MAPOK"};

static const struct ui_rect confirm_buttons[2] = {{250, 262, 116, 41}, {380, 262, 116, 41}};

static void pause_draw(struct ui_assets *a, int mission, int focus, int hover,
                       int pressed, int drag[4], int confirm, int confirm_focus)
{
    char name[16], text[64];
    int i, heading;
    SDL_Renderer *r = a->renderer;
    SDL_RenderClear(r);
    draw(a, "144", 0, 0);
    snprintf(name, sizeof name, "MISMAP%d", mission);
    if (theater_title(mission)) {       /* there is no picture of the Mac maps */
        SDL_SetRenderDrawColor(r, 0, 200, 0, 255);
        SDL_RenderDebugText(r, (float)ui_map_view.x + 16, (float)ui_map_view.y + 16,
                            theater_title(mission));
        snprintf(text, sizeof text, "briefing%d.txt", mission - UI_TRAINING_COUNT + 1);
        ui_wrap_text(r, theater_text(text), (float)ui_map_view.x + 16,
                     (float)ui_map_view.y + 40, 60, 0, 38);
    } else {
        draw(a, name, ui_map_view.x, ui_map_view.y);
    }
    for (i = 0; i < UI_PBTN_COUNT; i++) {
        char state = (pressed == i && hover == i) ? 'D' : 'F';
        if (focus != i && pressed != i) {
            state = 'U';
        }
        draw_button(a, pause_stem[i], state, &ui_pause_buttons[i]);
    }
    if (drag[0] >= 0) {
        heading = ui_map_heading(drag[0], drag[1], drag[2], drag[3]);
        SDL_SetRenderDrawColor(r, 255, 255, 0, 255);
        SDL_RenderLine(r, (float)drag[0], (float)drag[1], (float)drag[2], (float)drag[3]);
        if (heading >= 0) {
            snprintf(text, sizeof text, "Heading %03d", heading);
            SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
            SDL_RenderDebugText(r, (float)ui_pause_status.x + 8, (float)ui_pause_status.y + 14,
                                text);
        }
    }
    if (confirm) {
        SDL_FRect panel = {120, 165, 400, 150};
        SDL_Texture *t = asset(a, "MESQUESTIONA");
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(r, 0, 0, 0, 140);
        SDL_RenderFillRect(r, NULL);
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColor(r, 64, 66, 66, 255);
        SDL_RenderFillRect(r, &panel);
        SDL_SetRenderDrawColor(r, 200, 200, 200, 255);
        SDL_RenderRect(r, &panel);
        if (t) {
            /* six animation frames side by side */
            float w, h;
            SDL_GetTextureSize(t, &w, &h);
            w /= 6;
            SDL_FRect src = {(float)((SDL_GetTicks() / 120) % 6) * w, 0, w, h};
            SDL_FRect dst = {panel.x + 16, panel.y + (panel.h - h) / 2, w, h};
            SDL_RenderTexture(r, t, &src, &dst);
        }
        SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
        SDL_RenderDebugText(r, 250, 195, "Are you sure you wish to end");
        SDL_RenderDebugText(r, 250, 207, "this mission?");
        draw(a, confirm_focus == 0 ? "MESYESF" : "MESYESU", confirm_buttons[0].x, confirm_buttons[0].y);
        draw(a, confirm_focus == 1 ? "MESNOF" : "MESNOU", confirm_buttons[1].x, confirm_buttons[1].y);
    }
    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
}

/* Esc map during flight. *value: UI_PAUSE_RESUME, UI_PAUSE_RELOAD or
 * UI_PAUSE_END (only after the native confirmation). */
int ui_pause_map_screen(SDL_Renderer *renderer, const char *ui_dir, int mission,
                        int *value)
{
    struct ui_assets a = {0};
    int focus = UI_PBTN_RESUME, hover = UI_PBTN_NONE, pressed = UI_PBTN_NONE;
    int key_pressed = UI_PBTN_NONE, confirm = 0, confirm_focus = 1;
    int drag[4] = {-1, -1, -1, -1}, dragging = 0, result = 0, running = 1;
    a.renderer = renderer;
    a.dir = ui_dir;
    if (!asset(&a, "144") || !asset(&a, "MAPOKF")) {
        free_assets(&a);
        return -1;
    }
    *value = UI_PAUSE_RESUME;
    while (running) {
        SDL_Event e;
        int act = UI_PBTN_NONE, yes = -1;
        while (SDL_PollEvent(&e)) {
            float x, y;
            switch (e.type) {
            case SDL_EVENT_QUIT:
                SDL_PushEvent(&e);
                free_assets(&a);
                return 0;
            case SDL_EVENT_KEY_DOWN:
                if (e.key.repeat) break;
                if (confirm) {
                    if (e.key.key == SDLK_LEFT || e.key.key == SDLK_RIGHT) {
                        confirm_focus = e.key.key == SDLK_LEFT ? 0 : 1;
                    } else if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER ||
                               e.key.key == SDLK_SPACE) {
                        yes = confirm_focus == 0;
                    } else if (e.key.key == SDLK_Y) {
                        yes = 1;
                    } else if (e.key.key == SDLK_N || e.key.key == SDLK_ESCAPE) {
                        yes = 0;
                    }
                    break;
                }
                if (e.key.key == SDLK_LEFT) focus = ui_pause_step(focus, -1);
                else if (e.key.key == SDLK_RIGHT) focus = ui_pause_step(focus, 1);
                else if (e.key.key == SDLK_SPACE) key_pressed = focus;   /* held */
                else if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) act = focus;
                else if (e.key.key == SDLK_ESCAPE) act = UI_PBTN_END;
                break;
            case SDL_EVENT_KEY_UP:
                if (!confirm && e.key.key == SDLK_SPACE && key_pressed != UI_PBTN_NONE) {
                    act = key_pressed;
                    key_pressed = UI_PBTN_NONE;
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                if (confirm) {
                    if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT) confirm_focus = 0;
                    else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) confirm_focus = 1;
                    else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) yes = confirm_focus == 0;
                    else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST) yes = 0;
                    break;
                }
                if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_LEFT) focus = ui_pause_step(focus, -1);
                else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) focus = ui_pause_step(focus, 1);
                else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH) act = focus;
                else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_EAST) act = UI_PBTN_RESUME;
                else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_WEST) act = UI_PBTN_RELOAD;
                break;
            case SDL_EVENT_MOUSE_MOTION:
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
                x = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.x : e.button.x;
                y = e.type == SDL_EVENT_MOUSE_MOTION ? e.motion.y : e.button.y;
                SDL_RenderCoordinatesFromWindow(renderer, x, y, &x, &y);
                if (confirm) {
                    int i, h = -1;
                    for (i = 0; i < 2; i++) {
                        if (ui_point_in(&confirm_buttons[i], (int)x, (int)y)) h = i;
                    }
                    if (h >= 0 && e.type != SDL_EVENT_MOUSE_BUTTON_UP) confirm_focus = h;
                    if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && h >= 0) yes = h == 0;
                    break;
                }
                hover = ui_pause_button_at((int)x, (int)y);
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                    pressed = hover;
                    if (hover != UI_PBTN_NONE) {
                        focus = hover;
                    } else if (ui_point_in(&ui_map_view, (int)x, (int)y)) {
                        dragging = 1;
                        drag[0] = drag[2] = (int)x;
                        drag[1] = drag[3] = (int)y;
                    }
                } else if (e.type == SDL_EVENT_MOUSE_MOTION && dragging) {
                    drag[2] = (int)x;
                    drag[3] = (int)y;
                } else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                    if (pressed != UI_PBTN_NONE && pressed == hover) act = hover;
                    pressed = UI_PBTN_NONE;
                    dragging = 0;
                    drag[0] = -1;
                }
                break;
            default: break;
            }
        }
        if (yes >= 0) {
            confirm = 0;
            if (yes) {
                *value = UI_PAUSE_END;
                result = 1; running = 0;
            }
        } else if (act == UI_PBTN_END) {
            confirm = 1; confirm_focus = 1;
        } else if (act != UI_PBTN_NONE) {
            *value = ui_pause_command(act);
            result = 1; running = 0;
        }
        if (ui_snapshot_path && getenv("A10_UI_DEMO_CONFIRM")) {
            confirm = 1;    /* test aid: snapshot the confirmation box */
        }
        pause_draw(&a, mission, focus,
                   key_pressed != UI_PBTN_NONE ? key_pressed : hover,
                   key_pressed != UI_PBTN_NONE ? key_pressed : pressed, drag, confirm,
                   confirm_focus);
        if (ui_snapshot_path) {
            SDL_Surface *shot = SDL_RenderReadPixels(renderer, NULL);
            if (shot) {
                SDL_SaveBMP(shot, ui_snapshot_path);
                SDL_DestroySurface(shot);
            }
            result = 1; running = 0;
        }
        present(renderer);
    }
    free_assets(&a);
    return result;
}
