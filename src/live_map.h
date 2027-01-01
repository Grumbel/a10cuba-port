/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_LIVE_MAP_H
#define A10_LIVE_MAP_H

/* The map of a running mission. While it is open (OPTION_MAP) the runner sends
 * a report before each frame: {LIVE_REPORT, words, units} and that many 32-bit
 * words. Orders come back as records of host_input.h. No SDL or libc here.
 * docs/live-map.md has the functions of A10Sim.dll behind this. */

enum {
    LIVE_WORD_LIMIT = 1 << 16, LIVE_UNIT_LIMIT = 256, LIVE_POINT_LIMIT = 48,
    LIVE_ORDER_LIMIT = 1024,    /* words with one order */
    LIVE_TOKEN_KINDS = 5        /* tok1 to tok5 mark what a mission is about */
};
#define LIVE_REPORT 0xa10f0004u

/* A report begins with these words. */
enum live_head {
    LIVE_DONE,          /* orders carried out so far */
    LIVE_SYMBOLS,       /* size of the simulator's symbol table */
    LIVE_SPEED,         /* 1 normal, 2 triple */
    LIVE_VIEWED,        /* unit the player looks at, or 0 */
    LIVE_RESULT,        /* 1 the mission is won, -1 lost, 0 neither yet */
    LIVE_LABELS,        /* the symbols V1, V2, ... that name the waypoints in a script */
    /* For the goals of the mission (mission_goals.h). */
    LIVE_SCENARIO = LIVE_LABELS + LIVE_POINT_LIMIT,     /* which one, or 0 */
    LIVE_ALIVE,                 /* how many objects with each token */
    LIVE_DEAD = LIVE_ALIVE + LIVE_TOKEN_KINDS,
    LIVE_SPECIAL = LIVE_DEAD + LIVE_TOKEN_KINDS,    /* what else its victory test counts */
    LIVE_HEAD
};

/* LIVE_SCENARIO: LIVE_CUBA and the number of Cuba's class, or one of the Mac game. */
enum { LIVE_CUBA = 1 };
#define LIVE_MAC(theater, number) (0x100 | (theater) << 4 | (number))

/* Then for each unit these, POINTS times {x, y, z}, and the SCRIPT_WORDS of
 * its waypoints, written as in a mission database. */
enum live_unit {
    LIVE_NUMBER, LIVE_FLAGS, LIVE_SIDE, LIVE_X, LIVE_Y, LIVE_Z,
    LIVE_AHEAD_X, LIVE_AHEAD_Z, /* direction of the nose, 1 is 16384 */
    LIVE_KNOTS,
    LIVE_CURRENT,               /* waypoint it flies to, from 1, or 0 */
    LIVE_POINTS, LIVE_TOKENS, LIVE_SCRIPT_WORDS,
    LIVE_NAME,                  /* 12 bytes, zero-terminated */
    LIVE_UNIT_WORDS = LIVE_NAME + 3
};

enum live_flag {
    LIVE_FRIEND = 1, LIVE_EDITABLE = 2, LIVE_VISIBLE = 4, LIVE_AUTOPILOT = 8, LIVE_PLAYER = 16,
    LIVE_FREE = 32              /* the player can take it over */
};

enum live_order {
    LIVE_SET_PATH = 1,  /* words: current, points, tokens, {x, y, z}..., script */
    LIVE_NEXT,          /* fly to the next waypoint */
    LIVE_SET_AUTOPILOT, /* value: on */
    LIVE_VIEW,          /* look at the unit */
    LIVE_COCKPIT,       /* back into the player's aircraft */
    LIVE_SET_SPEED,     /* value: LIVE_SPEED */
    LIVE_TAKE_OVER      /* become the pilot of the unit */
};

#endif
