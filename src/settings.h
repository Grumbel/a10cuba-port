/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_SETTINGS_H
#define A10_SETTINGS_H

#include <stdbool.h>

/* Options of the menu, kept as "key = value" lines in the config file. */
enum setting {
    SET_FULLSCREEN, SET_WINDOW_WIDTH, SET_WINDOW_HEIGHT, SET_VSYNC,
    SET_POLYGONS,           /* 0: the game's own picture, 1: its polygons in OpenGL,
                             * 2: its world in a renderer of ours */
    SET_COCKPIT,            /* in the window. 0: the game's, 1: cockpit_gl.c */
    SET_SHADOWS,            /* of everything, with the new renderer */
    SET_VOLUME, SET_MUTE,
    SET_PAD_HELP,           /* while LB or RB is held */
    SET_PAD_SENSITIVITY,    /* percent, of the sticks around their centre */
    SET_VR_MIRROR,          /* enum vr_mirror */
    SET_VR_SCREEN,          /* percent */
    SET_VR_SMOOTH,          /* edges, with the new renderer */
    SET_VR_COCKPIT,         /* 0: the game's, 1: cockpit_gl.c */
    SET_COUNT
};

struct settings {
    int now[SET_COUNT];     /* in force, with the command line */
    int kept[SET_COUNT];    /* to be written */
    char *path;             /* null: keep nothing */
    bool changed;
};

/* Defaults, then the file at PATH if there is one. A file that cannot be
 * read as text is renamed to PATH.bad. */
void settings_load(struct settings *s, const char *path);
/* For this run only. */
void settings_override(struct settings *s, enum setting key, int value);
/* From the menu: in force and written by the next settings_save. */
void settings_set(struct settings *s, enum setting key, int value);
/* Returns false and prints why if the file cannot be written. */
bool settings_save(struct settings *s);

#endif
