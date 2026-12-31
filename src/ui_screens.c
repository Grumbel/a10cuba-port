/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "ui_screens.h"

#include "arenas.h"
#include "text.h"

#include "app_hooks.h"
#include "loadout.h"
#include "ui_layout.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TEXTURES 96

const char *ui_snapshot_path;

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
        /* The outcome of a mission lies over the map. */
        if (strstr(name, "WIN") || strstr(name, "LOSE"))
            SDL_SetSurfaceColorKey(surface, true, SDL_MapSurfaceRGB(surface, 0, 0, 0));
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

static void free_assets(struct ui_assets *a)
{
    int i;
    for (i = 0; i < a->count; i++) {
        if (a->textures[i]) {
            SDL_DestroyTexture(a->textures[i]);
        }
    }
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
    if (arena_of(mission) >= 0) mission = ARENA_ROW;    /* started in its place */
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

/* Part of picture NAME, with its corner at X, Y. */
static void draw_part(struct ui_assets *a, const char *name, int sx, int sy, int w, int h, int x, int y)
{
    SDL_FRect src = {(float)sx, (float)sy, (float)w, (float)h};
    SDL_FRect dst = {(float)x, (float)y, (float)w, (float)h};
    SDL_Texture *t = asset(a, name);
    if (t) SDL_RenderTexture(a->renderer, t, &src, &dst);
}

/* Which saved loadout SEL is, or -1. */
static int saved_as(const int sel[UI_STATIONS])
{
    int i;
    for (i = 0; i < loadout_saved_count(); i++) {
        if (!memcmp(loadout_saved(i), sel, UI_STATIONS * sizeof *sel)) return i;
    }
    return -1;
}

/* The player's loadouts, where the original has a comment. */
static void saved_draw(struct ui_assets *a, const int sel[UI_STATIONS], int focus)
{
    SDL_Renderer *r = a->renderer;
    int i, current = saved_as(sel);
    draw_part(a, "140", 14, 349, 82, 15, 14, 331);      /* over "Comments" */
    SDL_SetRenderDrawColor(r, 235, 235, 235, 255);
    text_draw(r, 18, 338, 11.5f, FONT_PLAIN, "SAVED:");
    if (!loadout_saved_count()) {
        SDL_SetRenderDrawColor(r, 0, 130, 0, 255);
        text_draw(r, 105, 337, 10, FONT_PLAIN, "none yet");
    }
    for (i = 0; i < loadout_saved_count(); i++) {
        struct ui_rect at = ui_saved_rect(i);
        SDL_FRect box = {(float)at.x, (float)at.y, (float)at.w - 1, (float)at.h};
        SDL_Rect clip = {at.x, at.y, at.w - 1, at.h};
        char name[48], text[64];
        ui_weapons_name(loadout_saved(i), name, sizeof name);
        snprintf(text, sizeof text, "%d  %s", i + 1, name);
        SDL_SetRenderDrawColor(r, 0, 200, 0, 255);
        if (i == current) SDL_RenderFillRect(r, &box);
        else if (i == focus) SDL_RenderRect(r, &box);
        if (i == current) SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_SetRenderClipRect(r, &clip);
        text_draw(r, box.x + 4, box.y + box.h / 2, 9.5f, FONT_PLAIN, text);
        SDL_SetRenderClipRect(r, NULL);
        if (i == current && i == focus) {
            SDL_SetRenderDrawColor(r, 235, 255, 235, 255);
            SDL_RenderRect(r, &box);
        }
    }
    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
}

/* FOCUS is a station, or from UI_STATIONS on a saved loadout; STATION the
 * last one of the former, which is described. */
static void weapons_draw(struct ui_assets *a, const int sel[UI_STATIONS], int focus,
                         int station, int fuel, int hover, int pressed, const char *message)
{
    static const char *const stem[UI_WBTN_COUNT] = {
        "WEPDEFLOAD", "WEPUNLOAD", "WEPLOAD", "WEPSAVE", "WEPCANCEL", "WEPOK"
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
        id = ui_type_weapon(type, sel[i]);
        if (id) {
            snprintf(name, sizeof name, "%d", ui_station_quantity(i, id));
            SDL_SetRenderDrawColor(a->renderer, 0, 200, 0, 255);
            text_draw(a->renderer, 334, dst.y + UI_WEAPON_ENTRY_H / 2.0f, 11, FONT_PLAIN, name);
            SDL_SetRenderDrawColor(a->renderer, 0, 0, 0, 255);
        }
    }
    saved_draw(a, sel, focus - UI_STATIONS);
    id = ui_type_weapon(ui_station_type(station), sel[station]);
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
        if (i == UI_WBTN_DELETE) {      /* its picture says "Load..." */
            const int x = ui_weapons_buttons[i].x, y = ui_weapons_buttons[i].y;
            draw_part(a, name, 22, 6, 27, 17, x + 49, y + 6);
            draw_part(a, name, 103, 6, 27, 17, x + 76, y + 6);
            SDL_SetRenderDrawColor(a->renderer, 0, state == 'U' ? 60 : 210, 0, 255);
            text_draw(a->renderer, (float)x + 74 - text_width(11.5f, FONT_PLAIN, "DELETE") / 2,
                      (float)y + 14, 11.5f, FONT_PLAIN, "DELETE");
            SDL_SetRenderDrawColor(a->renderer, 0, 0, 0, 255);
        }
    }
    SDL_SetRenderDrawColor(a->renderer, 200, 200, 200, 255);
    text_draw(a->renderer, 18, 471, 9, FONT_PLAIN, message);
    SDL_SetRenderDrawColor(a->renderer, 0, 0, 0, 255);
}

int ui_weapons_screen(SDL_Renderer *renderer, const char *ui_dir,
                      const char *game_dir, int mission, int sel[UI_STATIONS],
                      int *fuel, int *accepted)
{
    struct ui_assets a = {0};
    int focus = 0, station = 0, hover = UI_WBTN_NONE, pressed = UI_WBTN_NONE;
    int result = 0, running = 1, i;
    int doomed = -1;            /* the saved loadout to delete at the next press */
    bool pad = false;
    char message[96] = "";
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
        int load = -1;              /* saved loadout chosen this frame */
        int step = 0, move = 0;
        while (app_hooks.poll(&e)) {
            float x, y;
            int row;
            switch (e.type) {
            case SDL_EVENT_QUIT:
                result = 0; running = 0;
                break;
            case SDL_EVENT_KEY_DOWN:
                switch (e.key.key) {
                case SDLK_UP: move = -1; break;
                case SDLK_DOWN: move = 1; break;
                case SDLK_LEFT: step = -1; break;
                case SDLK_RIGHT: step = 1; break;
                case SDLK_D: act = UI_WBTN_DEFAULT; break;
                case SDLK_U: act = UI_WBTN_UNLOAD; break;
                case SDLK_S: act = UI_WBTN_SAVE; break;
                case SDLK_DELETE: act = UI_WBTN_DELETE; break;
                case SDLK_RETURN: case SDLK_KP_ENTER: act = UI_WBTN_OK; break;
                case SDLK_ESCAPE: act = UI_WBTN_CANCEL; break;
                default:
                    if (e.key.key >= SDLK_1 && e.key.key < SDLK_1 + UI_SAVED)
                        load = (int)(e.key.key - SDLK_1);
                    break;
                }
                pad = false;
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                pad = true;
                switch (e.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_DPAD_UP: move = -1; break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN: move = 1; break;
                case SDL_GAMEPAD_BUTTON_DPAD_LEFT: step = -1; break;
                case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: step = 1; break;
                case SDL_GAMEPAD_BUTTON_SOUTH: act = UI_WBTN_OK; break;
                case SDL_GAMEPAD_BUTTON_EAST: act = UI_WBTN_CANCEL; break;
                case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: act = UI_WBTN_SAVE; break;
                case SDL_GAMEPAD_BUTTON_WEST:
                    act = focus < UI_STATIONS ? UI_WBTN_DEFAULT : UI_WBTN_DELETE;
                    break;
                case SDL_GAMEPAD_BUTTON_NORTH: act = UI_WBTN_UNLOAD; break;
                default: break;
                }
                break;
            case SDL_EVENT_MOUSE_WHEEL:
                if (focus < UI_STATIONS) step = e.wheel.y > 0 ? -1 : 1;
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
                    load = ui_saved_at((int)x, (int)y);
                } else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                    if (pressed != UI_WBTN_NONE && pressed == hover) {
                        act = hover;
                    }
                    pressed = UI_WBTN_NONE;
                }
                break;
            default: break;
            }
            if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
                e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                message[0] = 0;
                if (act != UI_WBTN_DELETE && hover != UI_WBTN_DELETE) doomed = -1;
            }
            if (move) {
                const int rows = UI_STATIONS + loadout_saved_count();
                focus = (focus + move + rows) % rows;
            }
            if (step && focus < UI_STATIONS) {
                sel[focus] = ui_station_step(focus, sel[focus], step);
            } else if (step) {          /* the other column */
                const int other = focus + step * (UI_SAVED / 2);
                if (other >= UI_STATIONS && other < UI_STATIONS + loadout_saved_count()) focus = other;
            }
            move = step = 0;
            /* On a saved loadout OK takes it first. */
            if (act == UI_WBTN_OK && focus >= UI_STATIONS && e.type != SDL_EVENT_MOUSE_BUTTON_UP &&
                saved_as(sel) != focus - UI_STATIONS) {
                load = focus - UI_STATIONS;
                act = -1;
            }
            if (loadout_saved(load)) {
                memcpy(sel, loadout_saved(load), UI_STATIONS * sizeof *sel);
                focus = UI_STATIONS + load;
            }
            load = -1;
            if (act >= 0) break;        /* the rest belongs to what follows */
        }
        if (focus < UI_STATIONS) station = focus;
        if (act == UI_WBTN_SAVE) {
            bool kept;
            const int at = loadout_save(sel, &kept);
            if (at < 0) {
                snprintf(message, sizeof message, "No room: delete a saved loadout first");
            } else {
                snprintf(message, sizeof message, kept ? "Saved as %d" :
                         "Saved as %d until you quit: the file cannot be written", at + 1);
            }
        } else if (act == UI_WBTN_DELETE) {
            const int at = focus >= UI_STATIONS ? focus - UI_STATIONS : saved_as(sel);
            if (at < 0) {
                snprintf(message, sizeof message, "Choose a saved loadout to delete");
            } else if (doomed != at) {
                doomed = at;
                snprintf(message, sizeof message, "Delete %d? Press again", at + 1);
            } else {
                doomed = -1;
                snprintf(message, sizeof message, loadout_delete(at) ? "Deleted" :
                         "Deleted until you quit: the file cannot be written");
                if (focus >= UI_STATIONS + loadout_saved_count()) focus = station;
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
        weapons_draw(&a, sel, focus, station, *fuel, hover, pressed, *message ? message : pad ?
                     "D-pad: choose   A: OK   B: cancel   X: default, or delete a saved one   "
                     "Y: unload   RB: save" :
                     "Arrows: choose   Enter: OK   S: save   1-8: load   Delete: delete a saved one   "
                     "D: default   U: unload");
        if (ui_snapshot_path) {
            SDL_Surface *shot = SDL_RenderReadPixels(renderer, NULL);
            if (shot) {
                SDL_SaveBMP(shot, ui_snapshot_path);
                SDL_DestroySurface(shot);
            }
            result = 1; running = 0;
        }
        app_hooks.present(renderer);
    }
    free_assets(&a);
    return result;
}
