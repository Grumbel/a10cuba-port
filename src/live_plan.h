/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_LIVE_PLAN_H
#define A10_LIVE_PLAN_H

#include "live_map.h"
#include "mission_goals.h"
#include "mission_plan.h"

/* The units of a running mission as a Plan, so that the map can show and edit
 * both in the same way. */

/* What a PlanUnit has no place for; same index. */
struct live_info {
    uint32_t number, flags;
    int knots, current;         /* waypoint from 1, or 0 */
    double ahead_x, ahead_z;    /* direction of the nose */
    char name[12];
};

struct live_plan {
    uint32_t done, speed, viewed;
    int result;                 /* 1 the mission is won, -1 lost */
    struct mission_goal goals[GOALS_LIMIT];
    int ngoals;
    uint32_t labels[LIVE_POINT_LIMIT];
    bool scripts;               /* the simulator can use the database of the plan */
    struct live_info units[LIVE_UNIT_LIMIT];
};

/* Replace the units of MISSION by those of a report. Returns false and leaves
 * the plan as it is if the report is damaged. */
bool live_plan_read(struct live_plan *live, Plan *plan, int mission, const uint32_t *words,
                    size_t size, int units);
/* The words of LIVE_SET_PATH, or 0 if the simulator cannot take the path. */
size_t live_plan_write(const struct live_plan *live, const Plan *plan, const PlanPath *path,
                       int current, uint32_t words[LIVE_ORDER_LIMIT]);

#endif
