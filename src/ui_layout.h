/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_UI_LAYOUT_H
#define A10_UI_LAYOUT_H

/* Layout and selection logic of the native game screens, in the 640x480
 * pixel space of the original backgrounds. No SDL here so it can be tested. */

struct ui_rect {
    int x, y, w, h;
};

enum ui_screen {
    UI_SYNC_GAMEPAD = 0,        /* host request without a visible screen */
    UI_SCREEN_MISSIONS = 1,     /* the mission is over; never answered */
    UI_SCREEN_WEAPONS = 2,      /* before a flight, not from the runner */
    UI_SCREEN_PAUSE_MAP = 3
};

#define UI_TRAINING_COUNT 4
extern const struct ui_rect ui_map_view;

int ui_point_in(const struct ui_rect *r, int x, int y);

/* ---- weapons loadout ---------------------------------------------------- */

#define UI_STATIONS 11
#define UI_WEAPON_IDS 18        /* global weapon ids 0 (empty) .. 17 */
#define UI_WEAPON_W 229         /* description picture / strip entry sizes */
#define UI_WEAPON_ENTRY_W 212
#define UI_WEAPON_ENTRY_H 15
#define UI_STATION_ROW_H 26

enum ui_weapons_button {
    UI_WBTN_NONE = -1,
    UI_WBTN_DEFAULT = 0,
    UI_WBTN_UNLOAD,
    UI_WBTN_DELETE,
    UI_WBTN_SAVE,
    UI_WBTN_CANCEL,
    UI_WBTN_OK,
    UI_WBTN_COUNT
};

extern const struct ui_rect ui_weapons_stations, ui_weapons_desc,
    ui_weapons_buttons[UI_WBTN_COUNT], ui_weapons_fuel, ui_weapons_saved;

/* Pylon type 1..6 of a station (0..10): 1 2 3 4 5 6 5 4 3 2 1. */
int ui_station_type(int station);
/* Number of selectable weapons for a pylon type, and the global weapon id of
 * entry index (entry 0 is always "empty"). */
int ui_type_count(int type);
int ui_type_weapon(int type, int index);
/* Entry index of a weapon id on a pylon type, or 0 if not available. */
int ui_type_index(int type, int weapon);
/* Step the selection of a station by delta (wraps around). */
int ui_station_step(int station, int index, int delta);
/* How many of a weapon id a station carries. */
int ui_station_quantity(int station, int weapon);
/* Name for a set of weapons, from what it has most of: "6 Mk84, 4 HARM". */
void ui_weapons_name(const int sel[UI_STATIONS], char *text, int size);
/* The player's own loadouts, in two columns. */
#define UI_SAVED 8
struct ui_rect ui_saved_rect(int index);
int ui_saved_at(int x, int y);  /* or -1 */
/* Station row under the point, or -1. */
int ui_station_at(int x, int y);
int ui_weapons_button_at(int x, int y);
/* Parse a LoadOuts .lod header: 11 weapon ids, then a little-endian fuel
 * value in pounds. Returns 0 on success. Station selections come back as
 * entry indexes. */
int ui_lod_parse(const unsigned char *data, int size, int sel[UI_STATIONS],
                 int *fuel);


/* ---- in-flight map (Esc) -------------------------------------------------- */

enum ui_pause_button {
    UI_PBTN_NONE = -1,
    UI_PBTN_RELOAD = 0,
    UI_PBTN_END,
    UI_PBTN_RESUME,
    UI_PBTN_COUNT
};

/* Results sent to the game: the control ids of dialog 186. */
#define UI_PAUSE_RESUME 1
#define UI_PAUSE_RELOAD 1020
#define UI_PAUSE_END 1055

/* The runner adds one of them to the mission in its request for the map. */
#define UI_RESULT_WON 0x100
#define UI_RESULT_LOST 0x200

extern const struct ui_rect ui_pause_buttons[UI_PBTN_COUNT], ui_pause_status;

int ui_pause_button_at(int x, int y);
/* Next/previous button for left/right keys (no wrapping past the ends). */
int ui_pause_step(int current, int delta);
/* Control id reported to the game for a button. */
int ui_pause_command(int button);
/* Compass heading in degrees (0 = north, clockwise, 0..359) of a drag from
 * (x0,y0) to (x1,y1) in map pixels; -1 if the points coincide. */
int ui_map_heading(int x0, int y0, int x1, int y1);

#endif
