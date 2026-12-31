/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "loadout.h"

#include "ui_screens.h"

#include <stdio.h>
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

void loadout_format(const struct loadout *loadout, char *text, size_t size)
{
    size_t used = 0;
    for (int i = 0; i < UI_STATIONS && used < size; ++i)
        used += (size_t)snprintf(text + used, size - used, "%d,",
                                 ui_type_weapon(ui_station_type(i), loadout->stations[i]));
    if (used < size) snprintf(text + used, size - used, "%d", loadout->fuel);
}
