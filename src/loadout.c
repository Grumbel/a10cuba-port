/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "loadout.h"

#include "ui_screens.h"
#include "user_dirs.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { GAMES = 4, MISSIONS = 20 };

static struct {
    bool chosen;
    struct loadout loadout;
} choices[GAMES][MISSIONS];

/* Where the choice for a mission is, or -1. */
static int place(const char *theater, int mission)
{
    static const char *const names[GAMES] = {NULL, "germany", "redflag", "quickstart"};
    int game = 0;
    if (mission < 1 || mission > MISSIONS) return -1;
    if (theater)
        for (game = 1; game < GAMES && strcmp(names[game], theater);) ++game;
    return game < GAMES ? game * MISSIONS + mission - 1 : -1;
}

static bool get_default(const char *game_dir, int mission, struct loadout *out)
{
    return ui_weapons_default(game_dir, mission - 1, out->stations, &out->fuel) == 0;
}

bool loadout_get(const char *game_dir, const char *theater, int mission, struct loadout *out)
{
    int at = place(theater, mission);
    if (at < 0) return false;
    if (!loadout_changed(theater, mission)) return get_default(game_dir, mission, out);
    *out = choices[at / MISSIONS][at % MISSIONS].loadout;
    return true;
}

void loadout_set(const char *game_dir, const char *theater, int mission,
                 const struct loadout *loadout)
{
    struct loadout usual;
    int at = place(theater, mission);
    if (at < 0) return;
    choices[at / MISSIONS][at % MISSIONS].loadout = *loadout;
    choices[at / MISSIONS][at % MISSIONS].chosen =
        !get_default(game_dir, mission, &usual) || memcmp(&usual, loadout, sizeof usual);
}

bool loadout_changed(const char *theater, int mission)
{
    int at = place(theater, mission);
    return at >= 0 && choices[at / MISSIONS][at % MISSIONS].chosen;
}

static int saved[UI_SAVED][UI_STATIONS], saved_count = -1;

/* One set per line: the weapon ids of the stations. */
static void read_saved(void)
{
    char path[4096];
    const char *dir = user_dir(USER_DATA);
    saved_count = 0;
    if (!dir) return;
    snprintf(path, sizeof path, "%s/loadouts", dir);
    char *text = SDL_LoadFile(path, NULL);
    for (char *line = text; line && *line && saved_count < UI_SAVED;) {
        char *next = line + strcspn(line, "\n"), *p = line;
        int n = 0;
        if (*next) *next++ = 0;
        for (; n < UI_STATIONS; ++n) {
            char *end;
            long id = strtol(p, &end, 10);
            if (end == p || id < 0 || id >= UI_WEAPON_IDS) break;
            saved[saved_count][n] = ui_type_index(ui_station_type(n), (int)id);
            p = end;
        }
        saved_count += n == UI_STATIONS;
        line = next;
    }
    SDL_free(text);
}

static bool write_saved(void)
{
    char path[4096], temporary[4104], text[UI_SAVED * UI_STATIONS * 3 + 1] = "";
    const char *dir = user_dir(USER_DATA);
    size_t used = 0;
    if (!dir || !user_dir_create(dir)) return false;
    for (int i = 0; i < saved_count; ++i)
        for (int k = 0; k < UI_STATIONS; ++k)
            used += (size_t)snprintf(text + used, sizeof text - used, "%d%c",
                                     ui_type_weapon(ui_station_type(k), saved[i][k]),
                                     k + 1 < UI_STATIONS ? ' ' : '\n');
    snprintf(path, sizeof path, "%s/loadouts", dir);
    snprintf(temporary, sizeof temporary, "%s.new", path);
    if (SDL_SaveFile(temporary, text, used) && SDL_RenamePath(temporary, path)) return true;
    fprintf(stderr, "%s: %s\n", path, SDL_GetError());
    return false;
}

int loadout_saved_count(void)
{
    if (saved_count < 0) read_saved();
    return saved_count;
}

const int *loadout_saved(int index)
{
    return index >= 0 && index < loadout_saved_count() ? saved[index] : NULL;
}

int loadout_save(const int stations[UI_STATIONS], bool *kept)
{
    int count = loadout_saved_count();
    *kept = true;
    for (int i = 0; i < count; ++i)
        if (!memcmp(saved[i], stations, sizeof saved[i])) return i;
    if (count == UI_SAVED) return -1;
    memcpy(saved[saved_count++], stations, sizeof saved[0]);
    *kept = write_saved();
    return count;
}

bool loadout_delete(int index)
{
    if (!loadout_saved(index)) return true;
    --saved_count;
    memmove(saved[index], saved[index + 1], (size_t)(saved_count - index) * sizeof saved[0]);
    return write_saved();
}

void loadout_format(const struct loadout *loadout, char *text, size_t size)
{
    size_t used = 0;
    for (int i = 0; i < UI_STATIONS && used < size; ++i)
        used += (size_t)snprintf(text + used, size - used, "%d,",
                                 ui_type_weapon(ui_station_type(i), loadout->stations[i]));
    if (used < size) snprintf(text + used, size - used, "%d", loadout->fuel);
}
