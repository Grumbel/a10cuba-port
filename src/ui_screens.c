/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "ui_screens.h"

#include "text.h"

#include "app_hooks.h"
#include "arenas.h"
#include "ui_layout.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TEXTURES 96

const char *ui_snapshot_path;
const char *ui_theater_dir;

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

/* Title of a mission list entry, or null if there are pictures for it. */
static const char *entry_title(int index)
{
    static char titles[12][40], from[4096];
    static int count;
    if (!ui_theater_dir) return arena_title(index);
    if (strcmp(from, ui_theater_dir)) {     /* another theater than before */
        const char *p = theater_text("titles.txt");
        for (count = 0; *p && count < 12; ++count) {
            size_t n = strcspn(p, "\n");
            snprintf(titles[count], sizeof titles[0], "%.*s", (int)n, p);
            p += n + (p[n] == '\n');
        }
        snprintf(from, sizeof from, "%s", ui_theater_dir);
    }
    index -= UI_TRAINING_COUNT;
    return index >= 0 && index < count ? titles[index] : NULL;
}

/* The briefing of an entry that has a title. */
static const char *entry_text(int index)
{
    char file[24];
    if (!ui_theater_dir) return arena_briefing(index);
    snprintf(file, sizeof file, "briefing%d.txt", index - UI_TRAINING_COUNT + 1);
    return theater_text(file);
}

/* TEXT in a box, as large as it fits. */
static void text_box(SDL_Renderer *r, const char *text, float x, float y, float w, float h)
{
    float size = 12;
    while (size > 7 && 1.3f * size * (float)text_wrap(r, text, 0, 0, w, size, 0, 0, 0) > h)
        size -= 0.5f;
    text_wrap(r, text, x, y + 0.65f * size, w, size, 1.3f * size, 0, 100);
}

static void draw_button(struct ui_assets *a, const char *stem, char state,
                        const struct ui_rect *r)
{
    char name[40];
    snprintf(name, sizeof name, "%s%c", stem, state);
    draw(a, name, r->x, r->y);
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
        id = ui_type_weapon(type, sel[i]);
        if (id) {
            snprintf(name, sizeof name, "%d", ui_station_quantity(i, id));
            SDL_SetRenderDrawColor(a->renderer, 0, 200, 0, 255);
            text_draw(a->renderer, 334, dst.y + UI_WEAPON_ENTRY_H / 2.0f, 11, FONT_PLAIN, name);
            SDL_SetRenderDrawColor(a->renderer, 0, 0, 0, 255);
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
        while (app_hooks.poll(&e)) {
            float x, y;
            int row;
            switch (e.type) {
            case SDL_EVENT_QUIT:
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
        app_hooks.present(renderer);
    }
    free_assets(&a);
    return result;
}

/* ---- in-flight map (Esc) ---------------------------------------------------- */

static const char *const pause_stem[UI_PBTN_COUNT] = {"MAPRELOAD", "ENDMISSION", "MAPOK"};

static const struct ui_rect confirm_buttons[2] = {{250, 262, 116, 41}, {380, 262, 116, 41}};

static void pause_draw(struct ui_assets *a, int mission, int outcome, int focus, int hover,
                       int pressed, int drag[4], int confirm, int confirm_focus)
{
    char name[16], text[64];
    int i, heading;
    SDL_Renderer *r = a->renderer;
    SDL_RenderClear(r);
    draw(a, "144", 0, 0);
    snprintf(name, sizeof name, "MISMAP%d", mission);
    if (entry_title(mission)) {       /* no picture of the Mac maps and the arenas */
        SDL_SetRenderDrawColor(r, 0, 200, 0, 255);
        text_draw(r, (float)ui_map_view.x + 16, (float)ui_map_view.y + 20, 14, FONT_BOLD,
                  entry_title(mission));
        text_box(r, entry_text(mission), (float)ui_map_view.x + 16, (float)ui_map_view.y + 36,
                 (float)ui_map_view.w - 32, (float)ui_map_view.h - 44);
    } else {
        draw(a, name, ui_map_view.x, ui_map_view.y);
    }
    if (outcome) {
        snprintf(name, sizeof name, "MAP%s%s", mission < UI_TRAINING_COUNT ? "T" : "",
                 outcome == UI_RESULT_WON ? "WIN" : "LOSE");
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
            text_draw(r, (float)ui_pause_status.x + 8, (float)ui_pause_status.y + 18, 12,
                      FONT_PLAIN, text);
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
        text_draw(r, 250, 197, 13, FONT_PLAIN, "Are you sure you wish to end");
        text_draw(r, 250, 215, 13, FONT_PLAIN, "this mission?");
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
    const int outcome = mission & (UI_RESULT_WON | UI_RESULT_LOST);
    mission &= 0xff;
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
        while (app_hooks.poll(&e)) {
            float x, y;
            switch (e.type) {
            case SDL_EVENT_QUIT:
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
        pause_draw(&a, mission, outcome, focus,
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
        app_hooks.present(renderer);
    }
    free_assets(&a);
    return result;
}
