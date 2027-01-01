/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "settings.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct {
    const char *key;
    int initial, low, high;
} table[SET_COUNT] = {
    [SET_FULLSCREEN] = {"fullscreen", 0, 0, 1},
    [SET_WINDOW_WIDTH] = {"window-width", 0, 0, 16384},     /* 0: --scale */
    [SET_WINDOW_HEIGHT] = {"window-height", 0, 0, 16384},
    [SET_VSYNC] = {"vsync", 1, 0, 1},
    [SET_POLYGONS] = {"3d-view", 2, 0, 2},
    [SET_COCKPIT] = {"cockpit", 1, 0, 1},
    [SET_SHADOWS] = {"shadows", 1, 0, 1},
    [SET_VOLUME] = {"master-volume", 100, 0, 100},
    [SET_MUTE] = {"mute", 0, 0, 1},
    [SET_PAD_HELP] = {"gamepad-help", 1, 0, 1},
    [SET_PAD_SENSITIVITY] = {"gamepad-sensitivity", 100, 20, 100},
    [SET_VR_MIRROR] = {"vr-mirror", 0, 0, 3},
    [SET_VR_SCREEN] = {"vr-screen-size", 100, 50, 200},
    [SET_VR_SMOOTH] = {"vr-smooth-edges", 1, 0, 1},
    [SET_VR_COCKPIT] = {"vr-cockpit", 1, 0, 1},
};

void settings_load(struct settings *s, const char *path)
{
    char line[512], key[64];
    int value;
    bool damaged = false;
    memset(s, 0, sizeof *s);
    for (int i = 0; i < SET_COUNT; ++i) s->kept[i] = table[i].initial;
    if (path) {
        s->path = strdup(path);
        FILE *in = fopen(path, "r");
        while (in && !damaged && fgets(line, sizeof line, in)) {
            size_t n = strlen(line);
            /* A line without an end is cut off or longer than any of ours. */
            damaged = !n || (line[n - 1] != '\n' && !feof(in));
            if (sscanf(line, " %63[a-z0-9-] = %d", key, &value) != 2) continue;
            /* Before the scene renderer. Keep only a choice against OpenGL. */
            if (!strcmp(key, "opengl") && value == 0) s->kept[SET_POLYGONS] = 0;
            for (int i = 0; i < SET_COUNT; ++i) {
                if (!strcmp(key, table[i].key) && value >= table[i].low && value <= table[i].high)
                    s->kept[i] = value;
            }
        }
        if (in) damaged |= ferror(in) != 0;
        if (in) fclose(in);
        if (damaged) {
            char bad[4096];
            snprintf(bad, sizeof bad, "%s.bad", path);
            fprintf(stderr, "%s is damaged. Using the defaults; it is now %s\n", path, bad);
            rename(path, bad);
            for (int i = 0; i < SET_COUNT; ++i) s->kept[i] = table[i].initial;
        }
    }
    memcpy(s->now, s->kept, sizeof s->now);
}

void settings_override(struct settings *s, enum setting key, int value)
{
    s->now[key] = value;
}

void settings_set(struct settings *s, enum setting key, int value)
{
    s->now[key] = value;
    s->changed |= s->kept[key] != value;
    s->kept[key] = value;
}

bool settings_save(struct settings *s)
{
    char part[4096];
    if (!s->path || !s->changed) return true;
    snprintf(part, sizeof part, "%s.tmp", s->path);
    FILE *out = fopen(part, "w");
    bool ok = out != NULL;
    for (int i = 0; ok && i < SET_COUNT; ++i)
        ok = fprintf(out, "%s = %d\n", table[i].key, s->kept[i]) > 0;
    if (out && fclose(out) != 0) ok = false;
    if (!ok || rename(part, s->path) != 0) {
        fprintf(stderr, "Cannot write %s: %s\n", s->path, strerror(errno));
        return false;
    }
    s->changed = false;
    return true;
}
