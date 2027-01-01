/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "live_plan.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static bool whole(const uint32_t *words, size_t size, int units)
{
    size_t at = LIVE_HEAD;
    if (units < 0 || units > LIVE_UNIT_LIMIT || size < LIVE_HEAD) return false;
    for (int i = 0; i < units; ++i) {
        if (size - at < LIVE_UNIT_WORDS) return false;
        const uint32_t *u = words + at;
        at += LIVE_UNIT_WORDS;
        if (u[LIVE_POINTS] > LIVE_POINT_LIMIT || u[LIVE_SCRIPT_WORDS] > LIVE_WORD_LIMIT ||
            u[LIVE_TOKENS] > u[LIVE_SCRIPT_WORDS] ||
            size - at < 3 * u[LIVE_POINTS] + u[LIVE_SCRIPT_WORDS]) return false;
        at += 3 * u[LIVE_POINTS] + u[LIVE_SCRIPT_WORDS];
    }
    return at == size;
}

/* A path of its own for each unit. */
static bool make_room(Plan *plan, PlanMission *m, int units)
{
    PlanUnit *grown = realloc(m->units, ((size_t)units + 1) * sizeof *grown);
    if (!grown) return false;
    m->units = grown;
    if (units <= plan->npaths) return true;
    PlanPath **paths = realloc(plan->paths, (size_t)units * sizeof *paths);
    if (!paths) return false;
    plan->paths = paths;
    while (plan->npaths < units) {
        PlanPath *path = malloc(sizeof *path);
        if (!path) return false;
        plan->paths[plan->npaths++] = path;
    }
    return true;
}

bool live_plan_read(struct live_plan *live, Plan *plan, int mission, const uint32_t *words,
                    size_t size, int units)
{
    PlanMission *m = &plan->missions[mission];
    if (!whole(words, size, units) || !make_room(plan, m, units)) return false;
    live->done = words[LIVE_DONE];
    live->speed = words[LIVE_SPEED];
    live->viewed = words[LIVE_VIEWED];
    live->result = (int32_t)words[LIVE_RESULT];
    live->ngoals = mission_goals(words, live->goals);
    /* The simulator adds names of its own at the end of the table. */
    live->scripts = words[LIVE_SYMBOLS] >= plan->nsymbols;
    memcpy(live->labels, words + LIVE_LABELS, sizeof live->labels);
    m->nunits = units;
    words += LIVE_HEAD;
    for (int i = 0; i < units; ++i) {
        const int32_t *u = (const int32_t *)words;
        struct live_info *info = &live->units[i];
        PlanPath *path = plan->paths[i];
        *info = (struct live_info){.number = words[LIVE_NUMBER], .flags = words[LIVE_FLAGS],
                                   .knots = u[LIVE_KNOTS], .current = u[LIVE_CURRENT],
                                   .ahead_x = u[LIVE_AHEAD_X] / 16384.0,
                                   .ahead_z = u[LIVE_AHEAD_Z] / 16384.0};
        memcpy(info->name, words + LIVE_NAME, sizeof info->name - 1);
        m->units[i] = (PlanUnit){.name = "", .brain = info->name, .x = u[LIVE_X],
                                 .y = u[LIVE_Y], .z = u[LIVE_Z], .side = u[LIVE_SIDE],
                                 .node = words[LIVE_NUMBER], .discovered = true, .path = -1};
        memset(path, 0, sizeof *path);
        path->npoints = u[LIVE_POINTS];
        const int32_t *point = u + LIVE_UNIT_WORDS;
        for (int k = 0; k < path->npoints; ++k, point += 3) {
            path->points[k].x = point[0];
            path->points[k].y = point[1];
            path->points[k].z = point[2];
        }
        bool known = live->scripts && plan_take_script(plan, path, live->labels,
                                                        (const uint32_t *)point, words[LIVE_SCRIPT_WORDS], u[LIVE_TOKENS]);
        if (path->npoints) m->units[i].path = i;
        if (!known) m->units[i].locked = true;
        words += LIVE_UNIT_WORDS + 3 * path->npoints + words[LIVE_SCRIPT_WORDS];
    }
    return true;
}

size_t live_plan_write(const struct live_plan *live, const Plan *plan, const PlanPath *path,
                       int current, uint32_t words[LIVE_ORDER_LIMIT])
{
    size_t at = 3;
    int tokens = 0;
    words[0] = (uint32_t)current;
    words[1] = (uint32_t)path->npoints;
    for (int i = 0; i < path->npoints; ++i) {
        words[at++] = (uint32_t)(int32_t)lround(path->points[i].x);
        words[at++] = (uint32_t)(int32_t)lround(path->points[i].y);
        words[at++] = (uint32_t)(int32_t)lround(path->points[i].z);
    }
    size_t script = plan_put_script(plan, path, live->labels, words + at,
                                    LIVE_ORDER_LIMIT - at, &tokens);
    words[2] = (uint32_t)tokens;
    return script ? at + script : 0;
}
