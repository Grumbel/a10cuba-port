/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "replays.h"

#include "screen_tiers.h"
#include "ui_layout.h"
#include "user_dirs.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A text of lines "name value", an empty line, and the entries of the log as
 * little-endian words. */
static const char magic[] = "A-10 Cuba replay 1\n";
static const char kept_prefix[] = "kept-", suffix[] = ".a10replay";

static struct replay *list;
static int count;

static bool directory(char *path, size_t size)
{
    const char *dir = user_dir(USER_DATA);
    if (dir) snprintf(path, size, "%s/replays", dir);
    return dir != NULL;
}

static bool read_line(struct replay *r, const char *line)
{
    char name[16], ids[96];
    long long number = 0;
    int used = 0;
    if (sscanf(line, "%15s %n", name, &used) != 1) return false;
    const char *value = line + used;
    if (!strcmp(name, "title")) {
        SDL_strlcpy(r->title, value, sizeof r->title);
        return true;
    }
    if (!strcmp(name, "theater")) {
        SDL_strlcpy(r->theater, value, sizeof r->theater);
        for (const char *p = r->theater; *p; ++p)   /* it becomes part of a path */
            if (*p < 'a' || *p > 'z') return false;
        return true;
    }
    if (!strcmp(name, "screen"))
        return a10_screen_parse(value, &r->log.width, &r->log.height);
    if (!strcmp(name, "weapons")) {
        SDL_strlcpy(ids, value, sizeof ids);
        char *p = ids;
        for (int i = 0; i <= UI_STATIONS; ++i) {
            char *end;
            long id = strtol(p, &end, 10);
            if (end == p || id < 0 || (i < UI_STATIONS && (id >= UI_WEAPON_IDS || *end != ',')))
                return false;
            if (i == UI_STATIONS) r->loadout.fuel = (int)id;
            else r->loadout.stations[i] = ui_type_index(ui_station_type(i), (int)id);
            p = end + 1;
        }
        r->has_loadout = true;
        return true;
    }
    number = strtoll(value, NULL, 10);
    if (!strcmp(name, "mission")) r->mission = (int)SDL_clamp(number, 0, 1000);
    else if (!strcmp(name, "when")) r->when = (time_t)number;
    else if (!strcmp(name, "steps")) r->log.steps = (uint32_t)SDL_clamp(number, 0, UINT32_MAX);
    else if (!strcmp(name, "joystick")) r->log.joystick = number != 0;
    else if (!strcmp(name, "planned")) r->planned = number != 0;
    else if (!strcmp(name, "result")) r->log.result = (int)SDL_clamp(number, -1, 1);
    return true;    /* a later version may have more */
}

static bool read_replay(const char *path, struct replay *r, bool entries)
{
    char line[256];
    memset(r, 0, sizeof *r);
    FILE *in = fopen(path, "rb");
    if (!in) return false;
    SDL_strlcpy(r->path, path, sizeof r->path);
    const char *name = strrchr(path, '/');
    r->kept = !strncmp(name ? name + 1 : path, kept_prefix, sizeof kept_prefix - 1);
    bool ok = fgets(line, sizeof line, in) && !strcmp(line, magic), ended = false;
    while (ok && !ended) {
        ok = fgets(line, sizeof line, in) && strchr(line, '\n');
        if (!ok) break;
        line[strcspn(line, "\n")] = 0;
        ended = !*line;
        if (!ended) ok = read_line(r, line);
    }
    ok = ok && r->mission > 0 && r->log.steps > 0 && r->log.width;
    uint32_t words[REPLAY_WORDS * 256];
    size_t got;
    while (ok && entries &&
           (got = fread(words, REPLAY_WORDS * sizeof *words, 256, in)) > 0) {
        for (size_t i = 0; i < got * REPLAY_WORDS; ++i) words[i] = SDL_Swap32LE(words[i]);
        ok = replay_log_put(&r->log, r->log.count, words, got);
    }
    fclose(in);
    if (!ok) replay_log_free(&r->log);
    return ok;
}

bool replay_load(const char *path, struct replay *replay)
{
    return read_replay(path, replay, true) || SDL_SetError("The replay %s cannot be read.", path);
}

void replay_log_free(struct replay_log *log)
{
    free(log->words);
    memset(log, 0, sizeof *log);
}

bool replay_log_put(struct replay_log *log, size_t first, const uint32_t *words, size_t number)
{
    if (first > log->count || number > REPLAY_LIMIT || first + number > REPLAY_LIMIT) return false;
    if (first + number > log->room) {
        size_t room = SDL_max(first + number, log->room * 2 + 256);
        uint32_t *grown = realloc(log->words, room * REPLAY_WORDS * sizeof *grown);
        if (!grown) return false;
        log->words = grown;
        log->room = room;
    }
    if (number)
        memcpy(log->words + first * REPLAY_WORDS, words, number * REPLAY_WORDS * sizeof *words);
    log->count = first + number;
    return true;
}

static int newest_first(const void *a, const void *b)
{
    const struct replay *x = a, *y = b;
    if (x->when != y->when) return x->when < y->when ? 1 : -1;
    return strcmp(y->path, x->path);
}

void replays_refresh(void)
{
    char dir[4096], pattern[16], path[4096];
    int found = 0;
    free(list);
    list = NULL;
    count = 0;
    if (!directory(dir, sizeof dir)) return;
    snprintf(pattern, sizeof pattern, "*%s", suffix);
    char **names = SDL_GlobDirectory(dir, pattern, 0, &found);
    if (names && found) list = calloc((size_t)SDL_min(found, REPLAYS_LIMIT), sizeof *list);
    for (int i = 0; list && i < found && count < REPLAYS_LIMIT; ++i) {
        if ((size_t)snprintf(path, sizeof path, "%s/%s", dir, names[i]) >= sizeof path) continue;
        count += read_replay(path, &list[count], false);
    }
    SDL_free(names);
    if (list) qsort(list, (size_t)count, sizeof *list, newest_first);
}

int replays_count(void)
{
    return count;
}

struct replay *replays_get(int index)
{
    return index >= 0 && index < count ? &list[index] : NULL;
}

int replays_find(const char *path)
{
    for (int i = 0; i < count; ++i)
        if (!strcmp(list[i].path, path)) return i;
    return -1;
}

void replay_plan_file(const struct replay *replay, char *path, size_t size)
{
    SDL_snprintf(path, size, "%s.db", replay->path);
}

static bool write_replay(const struct replay *r)
{
    char temporary[4200], weapons[96];
    snprintf(temporary, sizeof temporary, "%s.new", r->path);
    FILE *out = fopen(temporary, "wb");
    if (!out) return SDL_SetError("%s cannot be written.", temporary);
    fprintf(out, "%stitle %s\nmission %d\nwhen %lld\nsteps %u\njoystick %d\nplanned %d\nresult %d\n"
            "screen %ux%u\n",
            magic, r->title, r->mission, (long long)r->when, (unsigned)r->log.steps,
            r->log.joystick, r->planned, r->log.result, r->log.width, r->log.height);
    if (*r->theater) fprintf(out, "theater %s\n", r->theater);
    if (r->has_loadout) {
        loadout_format(&r->loadout, weapons, sizeof weapons);
        fprintf(out, "weapons %s\n", weapons);
    }
    fputc('\n', out);
    for (size_t i = 0; i < r->log.count * REPLAY_WORDS; ++i) {
        uint32_t word = SDL_Swap32LE(r->log.words[i]);
        fwrite(&word, sizeof word, 1, out);
    }
    bool ok = !ferror(out);
    ok = fclose(out) == 0 && ok;
    if (ok && SDL_RenamePath(temporary, r->path)) return true;
    SDL_RemovePath(temporary);
    return SDL_SetError("%s cannot be written.", r->path);
}

bool replay_save(struct replay *r, const char *plan)
{
    char dir[4000], stamp[32], copy[4200];
    if (!directory(dir, sizeof dir) || !user_dir_create(dir))
        return SDL_SetError("There is no directory for replays.");
    r->when = time(NULL);
    r->planned = plan != NULL;
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", localtime(&r->when));
    for (int i = 0; i < 100; ++i) {
        snprintf(r->path, sizeof r->path, i ? "%s/%s-%d%s" : "%s/%s%.0d%s", dir, stamp, i, suffix);
        if (!SDL_GetPathInfo(r->path, NULL)) break;
    }
    replay_plan_file(r, copy, sizeof copy);
    if (plan && !SDL_CopyFile(plan, copy)) return false;
    if (!write_replay(r)) {
        if (plan) SDL_RemovePath(copy);
        return false;
    }
    replays_refresh();
    for (int i = 0, recent = 0; i < count; ++i)
        if (!list[i].kept && ++recent > REPLAYS_RECENT) replay_delete(i--);
    return true;
}

bool replay_keep(int index, bool keep)
{
    struct replay *r = replays_get(index);
    char path[4096], from[4200], to[4200];
    if (!r || r->kept == keep) return r != NULL;
    const char *name = strrchr(r->path, '/') + 1;
    snprintf(path, sizeof path, "%.*s%s%s", (int)(name - r->path), r->path, keep ? kept_prefix : "",
             keep ? name : name + sizeof kept_prefix - 1);
    if (SDL_GetPathInfo(path, NULL)) return SDL_SetError("%s exists.", path);
    replay_plan_file(r, from, sizeof from);
    snprintf(to, sizeof to, "%s.db", path);
    if (r->planned && !SDL_RenamePath(from, to)) return false;
    if (!SDL_RenamePath(r->path, path)) {
        if (r->planned) SDL_RenamePath(to, from);
        return false;
    }
    SDL_strlcpy(r->path, path, sizeof r->path);
    r->kept = keep;
    return true;
}

bool replay_delete(int index)
{
    char plan[4200];
    struct replay *r = replays_get(index);
    if (!r) return false;
    replay_plan_file(r, plan, sizeof plan);
    if (!SDL_RemovePath(r->path)) return false;
    if (r->planned) SDL_RemovePath(plan);
    memmove(r, r + 1, (size_t)(--count - index) * sizeof *list);
    return true;
}

void replay_time(uint32_t steps, char *text, size_t size)
{
    unsigned seconds = steps / REPLAY_STEPS_PER_SECOND;
    snprintf(text, size, "%u:%02u", seconds / 60, seconds % 60);
}
