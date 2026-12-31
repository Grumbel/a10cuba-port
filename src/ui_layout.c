/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "ui_layout.h"

#include <stdio.h>

/* Positions measured against the original background bitmap (resource 144). */
const struct ui_rect ui_map_view = {16, 17, 608, 408};

const struct ui_rect ui_pause_buttons[UI_PBTN_COUNT] = {
    {31, 437, 103, 31},         /* reload */
    {401, 437, 100, 30},        /* end mission */
    {505, 437, 100, 30},        /* resume */
};
const struct ui_rect ui_pause_status = {165, 434, 207, 36};

int ui_point_in(const struct ui_rect *r, int x, int y)
{
    return x >= r->x && y >= r->y && x < r->x + r->w && y < r->y + r->h;
}

/* ---- weapons loadout ---------------------------------------------------- */

/* Measured against background 140. */
const struct ui_rect ui_weapons_stations = {99, 41, 215, UI_STATIONS * UI_STATION_ROW_H};
const struct ui_rect ui_weapons_desc = {387, 41, 230, 280};
const struct ui_rect ui_weapons_buttons[UI_WBTN_COUNT] = {
    {39, 398, 148, 30},         /* default loadout */
    {190, 398, 146, 30},        /* unload all */
    {39, 431, 148, 29},         /* delete, in place of load */
    {190, 431, 146, 29},        /* save */
    {401, 439, 101, 31},        /* cancel */
    {504, 439, 101, 31},        /* ok */
};
const struct ui_rect ui_weapons_fuel = {391, 381, 236, 30};
const struct ui_rect ui_weapons_saved = {99, 329, 254, 56};     /* the comments */

/* Global weapon ids selectable on each pylon type, in the order of the
 * original strips (WEPSTAnDS); entry 0 is empty. */
static const signed char type_1[] = {0, 1, 2, 6, 9, 10, 11, 12};
static const signed char type_2[] = {0, 6, 8, 9, 10, 11, 12, 13, 14};
static const signed char type_3[] = {0, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17};
static const signed char type_4[] = {0, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17};
static const signed char type_5[] = {0, 9, 10, 11, 12, 13, 14, 15, 16};
static const signed char type_6[] = {0};

static const signed char *const type_tab[6] = {type_1, type_2, type_3, type_4, type_5, type_6};
static const int type_len[6] = {
    (int)sizeof type_1, (int)sizeof type_2, (int)sizeof type_3,
    (int)sizeof type_4, (int)sizeof type_5, (int)sizeof type_6
};

int ui_station_type(int station)
{
    if (station < 0 || station >= UI_STATIONS) {
        return 6;
    }
    return station <= 5 ? station + 1 : UI_STATIONS - station;
}

int ui_type_count(int type)
{
    return type >= 1 && type <= 6 ? type_len[type - 1] : 1;
}

int ui_type_weapon(int type, int index)
{
    if (type < 1 || type > 6 || index < 0 || index >= type_len[type - 1]) {
        return 0;
    }
    return type_tab[type - 1][index];
}

int ui_type_index(int type, int weapon)
{
    int i;
    for (i = 0; i < ui_type_count(type); i++) {
        if (ui_type_weapon(type, i) == weapon) {
            return i;
        }
    }
    return 0;
}

int ui_station_step(int station, int index, int delta)
{
    int n = ui_type_count(ui_station_type(station));
    index = (index + delta) % n;
    return index < 0 ? index + n : index;
}

int ui_station_quantity(int station, int weapon)
{
    /* The left stations and the centre; the right ones mirror them. From the
     * table at 0x45cbd8 of the exe. */
    static const unsigned char table[UI_WEAPON_IDS][6] = {
        {0}, {2}, {1}, {0, 0, 3}, {0, 0, 3}, {0, 0, 3}, {1, 1, 1, 1}, {0, 0, 4, 4},
        {0, 19, 19, 19}, {1, 1, 3, 3, 1}, {1, 1, 3, 3, 1}, {1, 1, 3, 3, 1}, {1, 1, 3, 3, 1},
        {0, 1, 1, 1, 1}, {0, 1, 1, 1, 1}, {0, 0, 1, 1, 1}, {0, 0, 1, 1, 1}, {0, 0, 1, 1}};
    if (station < 0 || station >= UI_STATIONS || weapon < 0 || weapon >= UI_WEAPON_IDS) return 0;
    return table[weapon][ui_station_type(station) - 1];
}

void ui_weapons_name(const int sel[UI_STATIONS], char *text, int size)
{
    static const char *const names[UI_WEAPON_IDS] = {
        "", "AIM-9", "ECM", "AGM-65B", "AGM-65D", "AGM-65E", "HARM", "Hellfire", "HVR",
        "Durandal", "Mk82", "Snakeye", "Mk82 LGB", "Mk83", "Mk83 LGB", "Mk84", "Mk84 LGB", "Mk20"};
    int count[UI_WEAPON_IDS] = {0}, i, n, used = 0;
    for (i = 0; i < UI_STATIONS; i++) {
        int id = ui_type_weapon(ui_station_type(i), sel[i]);
        count[id] += ui_station_quantity(i, id);
    }
    snprintf(text, (size_t)size, "Empty");
    for (n = 0; n < 2; n++) {
        int most = 0;
        for (i = 1; i < UI_WEAPON_IDS; i++) {
            if (count[i] > count[most]) most = i;
        }
        if (!count[most] || used >= size) break;
        used += snprintf(text + used, (size_t)(size - used), "%s%d %s", n ? ", " : "",
                         count[most], names[most]);
        count[most] = 0;
    }
}

struct ui_rect ui_saved_rect(int index)
{
    const int rows = UI_SAVED / 2;
    struct ui_rect r = ui_weapons_saved;
    r.w /= 2;
    r.h /= rows;
    r.x += index / rows * r.w;
    r.y += index % rows * r.h;
    return r;
}

int ui_saved_at(int x, int y)
{
    int i;
    for (i = 0; i < UI_SAVED; i++) {
        struct ui_rect r = ui_saved_rect(i);
        if (ui_point_in(&r, x, y)) return i;
    }
    return -1;
}

int ui_station_at(int x, int y)
{
    if (!ui_point_in(&ui_weapons_stations, x, y)) {
        return -1;
    }
    return (y - ui_weapons_stations.y) / UI_STATION_ROW_H;
}

int ui_weapons_button_at(int x, int y)
{
    int i;
    for (i = 0; i < UI_WBTN_COUNT; i++) {
        if (ui_point_in(&ui_weapons_buttons[i], x, y)) {
            return i;
        }
    }
    return UI_WBTN_NONE;
}

int ui_lod_parse(const unsigned char *data, int size, int sel[UI_STATIONS],
                 int *fuel)
{
    int i;
    if (size < UI_STATIONS + 4) {
        return -1;
    }
    for (i = 0; i < UI_STATIONS; i++) {
        sel[i] = ui_type_index(ui_station_type(i), data[i]);
    }
    *fuel = data[11] | data[12] << 8 | data[13] << 16 | data[14] << 24;
    return 0;
}

int ui_pause_button_at(int x, int y)
{
    int i;
    for (i = 0; i < UI_PBTN_COUNT; i++) {
        if (ui_point_in(&ui_pause_buttons[i], x, y)) {
            return i;
        }
    }
    return UI_PBTN_NONE;
}

int ui_pause_step(int current, int delta)
{
    int next = current + delta;
    if (next < 0 || next >= UI_PBTN_COUNT) {
        return current;
    }
    return next;
}

int ui_pause_command(int button)
{
    switch (button) {
    case UI_PBTN_RELOAD: return UI_PAUSE_RELOAD;
    case UI_PBTN_END: return UI_PAUSE_END;
    case UI_PBTN_RESUME: return UI_PAUSE_RESUME;
    default: return 0;
    }
}

/* atan(r) in degrees for r = num/den in [0,1], rational approximation with
 * an error below half a degree. */
static int atan_deg(int num, int den)
{
    long r = den ? (long)num * 1000 / den : 0;
    long a = 45 * r - r * (r - 1000) / 1000 * (14000 + 3900 * r / 1000) / 1000;
    return (int)((a + 500) / 1000);
}

int ui_map_heading(int x0, int y0, int x1, int y1)
{
    int dx = x1 - x0, dy = y0 - y1;
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    int deg;
    if (!dx && !dy) {
        return -1;
    }
    deg = ax <= ay ? atan_deg(ax, ay) : 90 - atan_deg(ay, ax);
    if (dx >= 0 && dy >= 0) return deg % 360;
    if (dx >= 0) return (180 - deg) % 360;
    if (dy < 0) return (180 + deg) % 360;
    return (360 - deg) % 360;
}
