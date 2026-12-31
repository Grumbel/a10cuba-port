/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_LOADOUT_H
#define A10_LOADOUT_H

#include "ui_layout.h"

#include <stdbool.h>
#include <stddef.h>

/* Weapons and fuel of the player's aircraft. Each mission has its default,
 * and keeps what the player chooses until the program ends. */
struct loadout {
    int stations[UI_STATIONS];  /* entry index per station (ui_layout.h) */
    int fuel;
};

/* For list entry MISSION (from 1) of THEATER (null for A-10 Cuba!). Returns
 * false if nothing was chosen and GAME_DIR has no default. */
bool loadout_get(const char *game_dir, const char *theater, int mission, struct loadout *out);
/* Remember a choice; choosing the default forgets it. */
void loadout_set(const char *game_dir, const char *theater, int mission,
                 const struct loadout *loadout);
/* Whether the mission has another loadout than its default. */
bool loadout_changed(const char *theater, int mission);
/* The player's own sets of weapons, for any mission. They are kept in the
 * file "loadouts" of the user's data directory. */
int loadout_saved_count(void);
const int *loadout_saved(int index);    /* entry index per station */
/* Returns the place of the new set or of an equal one, or -1 if all UI_SAVED
 * are taken. *KEPT tells whether the file could be written. */
int loadout_save(const int stations[UI_STATIONS], bool *kept);
bool loadout_delete(int index);         /* returns the same as *KEPT */
/* As the runner's --loadout wants it. */
void loadout_format(const struct loadout *loadout, char *text, size_t size);

#endif
