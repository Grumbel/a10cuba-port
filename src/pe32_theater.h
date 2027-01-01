/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* Scenarios of the Mac game A-10 Attack! for the A-10 Cuba! simulator.
 *
 * Each mission has a scenario class: time of day, ground colour, weather and
 * the victory test. Cuba's classes are part of A10Sim.dll; the Mac ones ship
 * as 68k objects next to the theater databases (docs/mac-attack.md) and are
 * written again here. */
#ifndef A10_PE32_THEATER_H
#define A10_PE32_THEATER_H

#include "pe32_win32.h"

enum a10_theater { A10_GERMANY = 1, A10_RED_FLAG, A10_QUICK_START };

struct a10_scenario {
    unsigned char theater, number;
    int time;                       /* seconds since midnight * 60 */
    unsigned char red, green, blue; /* ground */
    unsigned char ground;           /* 1 water, 3 land, 5 desert */
    unsigned char clouds;
    short haze;                     /* 0: keep the default */
    short knots;
    unsigned short wind;            /* direction, 65536 = full circle */
};

#define A10_TOKENS 20

/* What a victory test looks at. Mission objects carry a token type, "tok1"
 * and so on. */
struct a10_tally {
    int alive[A10_TOKENS], dead[A10_TOKENS];
    int taxiing;    /* tok1 aircraft that are taxiing */
    int stopped;    /* tok1 vehicles that stand still */
    int climbed;    /* tok1 aircraft above 200 feet */
    int landed;     /* tok2 aircraft at rest on the target airfield */
    int passed;     /* tok3 vehicles beyond their fourth waypoint */
    int buildings;  /* defended buildings that still stand */
};

/* Scenario of the mission group NAME ("germny0", "redflg1", "qs0"), or null
 * if this is not a mission of the Mac game. */
const struct a10_scenario *a10_scenario_find(const char *name);

/* 1: mission won, -1: lost, 0: undecided */
int a10_scenario_verdict(const struct a10_scenario *scenario,
                         const struct a10_tally *tally);

/* The Mac scenario of the running mission and what its victory test counted
 * last, or null in one of Cuba's. */
const struct a10_scenario *pe32_theater_tally(struct a10_tally *tally);

/* Let a loaded A10Sim.dll create these scenarios. Returns 0, or -1 without
 * changing anything if the DLL is not the known version. */
int pe32_theater_install(pe32_u8 *image, pe32_u32 size);

#endif
