/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "mission_goals.h"

#include <string.h>

enum { MAC_GERMANY = 1, MAC_RED_FLAG };

int mission_goals(const uint32_t *head, struct mission_goal goals[GOALS_LIMIT])
{
    const int scenario = (int)head[LIVE_SCENARIO], result = (int32_t)head[LIVE_RESULT];
    const int special = (int32_t)head[LIVE_SPECIAL];
    int dead[LIVE_TOKEN_KINDS + 1] = {0}, all[LIVE_TOKEN_KINDS + 1] = {0}, n = 0, kinds = 0;
    for (int i = 1; i <= LIVE_TOKEN_KINDS; ++i) {
        dead[i] = (int32_t)head[LIVE_DEAD + i - 1];
        all[i] = dead[i] + (int32_t)head[LIVE_ALIVE + i - 1];
        kinds += dead[i] > 0;
    }
#define GOAL(kind, name, done, needed) \
    (goals[n++] = (struct mission_goal){name, GOAL_##kind, done, needed})
    switch (scenario) {
    case LIVE_CUBA + 0:
        GOAL(NEEDED, "Runway destroyed", dead[1], 1);
        GOAL(NEEDED, "Ammo dumps destroyed", dead[2], 3);
        break;
    case LIVE_CUBA + 1:
        GOAL(EITHER, "Cargo ships at the docks", special, 1);
        GOAL(EITHER, "Enemy ships sunk", dead[2], 4);
        GOAL(LIMIT, "Cargo ships lost", dead[1], 3);
        break;
    case LIVE_CUBA + 2:
        GOAL(NEEDED, "Tanks stopped", all[1] - special, all[1]);
        break;
    case LIVE_CUBA + 3:
        GOAL(EITHER, "Bridge destroyed in time", special ? 0 : dead[2], 1);
        GOAL(EITHER, "Tanks destroyed", dead[1], all[1]);
        GOAL(LIMIT, "Tanks at the cliffs of Maisi", special, 0);
        break;
    case LIVE_CUBA + 4:
        GOAL(NEEDED, "Intelligence unit destroyed", dead[1], 1);
        GOAL(LIMIT, "Civilian buildings destroyed", dead[2], 1);
        break;
    case LIVE_CUBA + 5:
        GOAL(NEEDED, "Factory destroyed", dead[1], 1);
        GOAL(NEEDED, "Oil tanks destroyed", dead[2], 5);
        break;
    case LIVE_CUBA + 6:
        GOAL(NEEDED, "An-124s destroyed", dead[2], 3);
        GOAL(NEEDED, "Tracked vehicles destroyed", dead[1], all[1] / 2 + 1);
        break;
    case LIVE_CUBA + 7:
        GOAL(NEEDED, "727 at the rendezvous", 0, 1);
        GOAL(LIMIT, "727 lost", dead[1], 1);
        break;
    case LIVE_CUBA + 8:
        GOAL(NEEDED, "Tobacco trucks destroyed", dead[1], all[1] / 2 + 1);
        break;
    case LIVE_CUBA + 9:
        GOAL(NEEDED, "Cargo ships sunk", dead[1], 10);
        GOAL(NEEDED, "Oil tankers sunk", dead[2], 4);
        break;
    case LIVE_CUBA + 10: GOAL(NEEDED, "Substation destroyed", dead[1], 1); break;
    case LIVE_CUBA + 11: GOAL(NEEDED, "Hacienda destroyed", dead[1], 1); break;
    case LIVE_CUBA + 18: GOAL(NEEDED, "Climb to 2000 ft", 0, 1); break;
    case LIVE_CUBA + 19: GOAL(NEEDED, "Land without damage", 0, 1); break;
    case LIVE_CUBA + 20: GOAL(NEEDED, "Targets destroyed", dead[1], 5); break;
    case LIVE_CUBA + 21: GOAL(NEEDED, "Aircraft destroyed", dead[1] + dead[2], 2); break;
    case LIVE_MAC(MAC_GERMANY, 0): GOAL(NEEDED, "Fuel tanks destroyed", dead[1], 6); break;
    case LIVE_MAC(MAC_GERMANY, 1): GOAL(NEEDED, "Ferry sunk", dead[1], 1); break;
    case LIVE_MAC(MAC_GERMANY, 2):
        GOAL(NEEDED, "An-124s destroyed", dead[1], 5);
        GOAL(LIMIT, "An-124s landed", special, 1);
        break;
    case LIVE_MAC(MAC_GERMANY, 3):
        GOAL(NEEDED, "S-1 guns destroyed", dead[2], all[2]);
        GOAL(NEEDED, "BMP-2s destroyed", dead[1], all[1]);
        GOAL(LIMIT, "BMP-2s at the base", special, 1);
        break;
    case LIVE_MAC(MAC_GERMANY, 4):
        GOAL(NEEDED, "Su-25 attacks over", dead[3] + special, all[3]);
        GOAL(LIMIT, "Frigates lost", dead[2], 1);
        GOAL(LIMIT, "Tornadoes lost", dead[1], all[1]);
        break;
    case LIVE_MAC(MAC_GERMANY, 5):
        GOAL(NEEDED, "Vehicles at the docks destroyed", dead[1], all[1]);
        GOAL(NEEDED, "A-10s back at the base", special, 1);
        break;
    case LIVE_MAC(MAC_GERMANY, 6):
        GOAL(NEEDED, "M1 tanks in the garrison", special, 2);
        GOAL(LIMIT, "M1 tanks lost", dead[1], all[1]);
        break;
    case LIVE_MAC(MAC_GERMANY, 7):
        GOAL(NEEDED, "Huchuan boats sunk", dead[1], all[1] - 2);
        GOAL(NEEDED, "T-62 tanks destroyed", dead[2], all[2]);
        break;
    case LIVE_MAC(MAC_RED_FLAG, 0): GOAL(NEEDED, "Kinds of targets destroyed", kinds, 5); break;
    case LIVE_MAC(MAC_RED_FLAG, 1): GOAL(NEEDED, "Climb to 200 ft", 0, 1); break;
    case LIVE_MAC(MAC_RED_FLAG, 2): GOAL(NEEDED, "Land without damage", 0, 1); break;
    case LIVE_MAC(MAC_RED_FLAG, 3): GOAL(NEEDED, "Mirages destroyed", dead[1] + dead[2], 2); break;
    default: break;
    }
#undef GOAL
    int kept = 0;
    for (int i = 0; i < n; ++i) {
        struct mission_goal g = goals[i];
        /* Nothing of the kind is there (yet). */
        if (g.needed <= 0 && !(g.kind == GOAL_LIMIT && scenario == LIVE_CUBA + 3)) continue;
        /* What was true for a moment, such as the altitude, decides for good. */
        if (result > 0 && g.kind == GOAL_NEEDED && g.done < g.needed) g.done = g.needed;
        goals[kept++] = g;
    }
    return kept;
}

bool mission_goal_done(const struct mission_goal *goal)
{
    return goal->needed > 0 && goal->done >= goal->needed;
}

int mission_goals_done(const struct mission_goal *goals, int count, int *total)
{
    int done = 0, either = 0, met = 0;
    *total = 0;
    for (int i = 0; i < count; ++i) {
        if (goals[i].kind == GOAL_LIMIT) continue;
        if (goals[i].kind == GOAL_EITHER) {
            either = 1;
            met |= mission_goal_done(&goals[i]);
        } else {
            ++*total;
            done += mission_goal_done(&goals[i]);
        }
    }
    *total += either;
    return done + met;
}

uint32_t mission_goals_scenario(const char *theater, int entry)
{
    /* The numbers of the groups, in the order of the titles. */
    static const unsigned char cuba[] = {18, 19, 20, 21, 0, 1, 2, 4, 6, 8, 3, 7, 5, 9, 10, 11};
    static const unsigned char germany[] = {0, 1, 5, 3, 2, 7, 4, 6};
    static const unsigned char red_flag[] = {1, 2, 0, 3};
    if (entry < 1) return 0;
    if (!theater) {
        return entry <= (int)sizeof cuba ? LIVE_CUBA + cuba[entry - 1] : 0;
    }
    if (!strcmp(theater, "germany") && entry <= (int)sizeof germany) {
        return LIVE_MAC(MAC_GERMANY, germany[entry - 1]);
    }
    if (!strcmp(theater, "redflag") && entry <= (int)sizeof red_flag) {
        return LIVE_MAC(MAC_RED_FLAG, red_flag[entry - 1]);
    }
    return 0;
}

bool mission_goals_describe(uint32_t scenario, const char **win, const char **lose)
{
    /* The same tests as in mission_goals(), see docs/live-map.md. */
    static const struct { uint32_t scenario; const char *win, *lose; } goals[] = {
        {LIVE_CUBA + 0, "Destroy the runway and 3 ammo dumps.", NULL},
        {LIVE_CUBA + 1, "Get a cargo ship to the docks, or sink 4 enemy ships.",
         "3 cargo ships are sunk."},
        {LIVE_CUBA + 2, "Stop all tanks.", "A tank gets near the base."},
        {LIVE_CUBA + 3, "Destroy all tanks, or the bridge before a tank is across.",
         "A tank gets to the cliffs of Maisi."},
        {LIVE_CUBA + 4, "Destroy the intelligence unit.", "A civilian building is destroyed."},
        {LIVE_CUBA + 5, "Destroy the factory and 5 oil tanks.", NULL},
        {LIVE_CUBA + 6, "Destroy the 3 An-124s and more than half of the tracked vehicles.",
         "An An-124 drops all its troops."},
        {LIVE_CUBA + 7, "The 727 gets to the rendezvous.", "The 727 is destroyed."},
        {LIVE_CUBA + 8, "Destroy more than half of the tobacco trucks.", NULL},
        {LIVE_CUBA + 9, "Sink 10 cargo ships and 4 oil tankers.", NULL},
        {LIVE_CUBA + 10, "Destroy the substation.", NULL},
        {LIVE_CUBA + 11, "Destroy the hacienda.", NULL},
        {LIVE_CUBA + 18, "Climb above 2000 ft.", NULL},
        {LIVE_CUBA + 19, "Land without damage.", NULL},
        {LIVE_CUBA + 20, "Destroy 5 targets.", NULL},
        {LIVE_CUBA + 21, "Shoot down 2 aircraft.", NULL},
        {LIVE_MAC(MAC_GERMANY, 0), "Destroy 6 fuel tanks.", NULL},
        {LIVE_MAC(MAC_GERMANY, 1), "Sink the ferry.", NULL},
        {LIVE_MAC(MAC_GERMANY, 2), "Destroy all 5 An-124s.", "An An-124 lands and taxies in."},
        {LIVE_MAC(MAC_GERMANY, 3), "Destroy all BMP-2s and S-1 guns.", "A BMP-2 gets to the base."},
        {LIVE_MAC(MAC_GERMANY, 4), "Protect the ships until the Su-25 attacks are over.",
         "A frigate or all Tornadoes are lost."},
        {LIVE_MAC(MAC_GERMANY, 5),
         "Destroy all vehicles at the docks and bring an A-10 back to the base.", NULL},
        {LIVE_MAC(MAC_GERMANY, 6), "Get 2 M1 tanks to the garrison.", "All M1 tanks are lost."},
        {LIVE_MAC(MAC_GERMANY, 7), "Sink all but 2 Huchuan boats and destroy all T-62 tanks.",
         "The defended buildings are destroyed."},
        {LIVE_MAC(MAC_RED_FLAG, 0), "Destroy a target of each of the 5 kinds.", NULL},
        {LIVE_MAC(MAC_RED_FLAG, 1), "Climb above 200 ft.", NULL},
        {LIVE_MAC(MAC_RED_FLAG, 2), "Land without damage.", NULL},
        {LIVE_MAC(MAC_RED_FLAG, 3), "Shoot down both Mirages.", NULL},
    };
    for (unsigned i = 0; i < sizeof goals / sizeof *goals; ++i) {
        if (goals[i].scenario != scenario) continue;
        *win = goals[i].win;
        *lose = goals[i].lose;
        return true;
    }
    *win = *lose = NULL;
    return false;
}
