/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "mission_goals.h"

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
