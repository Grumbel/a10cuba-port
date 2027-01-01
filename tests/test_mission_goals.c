/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#undef NDEBUG
#include <assert.h>
#include <string.h>

#include "mission_goals.h"

static struct mission_goal goals[GOALS_LIMIT];
static int total;

/* Alive and destroyed objects of the first two tokens. */
static int count(uint32_t scenario, int alive1, int dead1, int alive2, int dead2, int special,
                 int result)
{
    uint32_t head[LIVE_HEAD] = {0};
    head[LIVE_SCENARIO] = scenario;
    head[LIVE_RESULT] = (uint32_t)result;
    head[LIVE_ALIVE] = (uint32_t)alive1;
    head[LIVE_ALIVE + 1] = (uint32_t)alive2;
    head[LIVE_DEAD] = (uint32_t)dead1;
    head[LIVE_DEAD + 1] = (uint32_t)dead2;
    head[LIVE_SPECIAL] = (uint32_t)special;
    return mission_goals(head, goals);
}

static int done(int n)
{
    return mission_goals_done(goals, n, &total);
}

int main(void)
{
    /* Airstrike: the runway and three ammo dumps. */
    assert(done(count(LIVE_CUBA, 1, 0, 1, 2, 0, 0)) == 0 && total == 2);
    assert(goals[1].done == 2 && goals[1].needed == 3);
    assert(done(count(LIVE_CUBA, 0, 1, 1, 2, 0, 0)) == 1);
    assert(done(count(LIVE_CUBA, 0, 1, 0, 3, 0, 0)) == 2);

    /* Blockade: one ship at the docks or no enemy is enough. */
    assert(count(LIVE_CUBA + 1, 1, 2, 3, 1, 0, 0) == 3);
    assert(done(3) == 0 && total == 1);
    assert(goals[2].kind == GOAL_LIMIT && goals[2].done == 2 && goals[2].needed == 3);
    assert(done(count(LIVE_CUBA + 1, 3, 0, 4, 0, 1, 0)) == 1 && total == 1);
    assert(done(count(LIVE_CUBA + 1, 3, 0, 0, 4, 0, 0)) == 1);

    /* The Breech: tanks without a path have stopped. */
    assert(count(LIVE_CUBA + 2, 5, 3, 0, 0, 4, 0) == 1);
    assert(goals[0].done == 4 && goals[0].needed == 8);

    /* Bridge Buster: too late once a tank is across. */
    assert(done(count(LIVE_CUBA + 3, 5, 2, 0, 1, 0, 0)) == 1);
    assert(done(count(LIVE_CUBA + 3, 5, 2, 0, 1, 1, 0)) == 0);

    /* More than half of the vehicles and all three transports. */
    count(LIVE_CUBA + 6, 6, 4, 3, 0, 0, 0);
    assert(goals[1].needed == 6 && !mission_goal_done(&goals[1]));

    /* Nothing counts a climb, but it is accomplished once the mission is won. */
    assert(done(count(LIVE_CUBA + 18, 1, 0, 0, 0, 0, 0)) == 0 && total == 1);
    assert(done(count(LIVE_CUBA + 18, 1, 0, 0, 0, 0, 1)) == 1);
    assert(done(count(LIVE_CUBA + 18, 1, 0, 0, 0, 0, -1)) == 0);

    /* Mac missions: Demolition Crew, and Red Flag 3 with two kinds hit. */
    count(LIVE_MAC(1, 7), 2, 2, 5, 1, 0, 0);
    assert(mission_goal_done(&goals[0]) && goals[1].done == 1 && goals[1].needed == 6);
    count(LIVE_MAC(2, 0), 0, 3, 1, 1, 0, 0);
    assert(goals[0].done == 2 && goals[0].needed == 5);

    /* No goals, and none for objects that are not there. */
    assert(count(0, 1, 1, 1, 1, 1, 0) == 0 && count(LIVE_MAC(3, 0), 1, 1, 1, 1, 1, 0) == 0);
    assert(count(LIVE_CUBA + 2, 0, 0, 0, 0, 0, 0) == 0);
    for (uint32_t i = 0; i < 0x200; ++i) assert(count(i, 2, 2, 2, 2, 1, 0) <= GOALS_LIMIT);

    /* The menu: each listed mission has a description that wins. */
    const char *win, *lose;
    assert(mission_goals_scenario(NULL, 1) == LIVE_CUBA + 18);
    assert(mission_goals_scenario(NULL, 11) == LIVE_CUBA + 3);       /* Bridge Buster */
    assert(mission_goals_scenario("germany", 3) == LIVE_MAC(1, 5));   /* Docklands */
    assert(mission_goals_scenario("redflag", 3) == LIVE_MAC(2, 0));   /* Air-To-Ground */
    assert(!mission_goals_scenario(NULL, 17) && !mission_goals_scenario("quickstart", 1));
    assert(!mission_goals_scenario("germany", 0) && !mission_goals_scenario("germany", 9));
    for (int i = 1; i <= 16; ++i)
        assert(mission_goals_describe(mission_goals_scenario(NULL, i), &win, &lose) && win);
    for (int i = 1; i <= 8; ++i)
        assert(mission_goals_describe(mission_goals_scenario("germany", i), &win, &lose));
    for (int i = 1; i <= 4; ++i)
        assert(mission_goals_describe(mission_goals_scenario("redflag", i), &win, &lose));
    assert(mission_goals_describe(LIVE_CUBA + 1, &win, &lose) && strstr(lose, "cargo ships"));
    assert(mission_goals_describe(LIVE_CUBA, &win, &lose) && !lose);
    assert(!mission_goals_describe(0, &win, &lose) && !win && !lose);
    return 0;
}
