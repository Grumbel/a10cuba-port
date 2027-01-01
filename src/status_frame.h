/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_STATUS_FRAME_H
#define A10_STATUS_FRAME_H

/* What the pilot has set. The runner sends it after the first step and after
 * each one that has changed it: {STATUS_FRAME, STATUS_WORDS, number of the
 * aircraft} and that many signed words. */
#define STATUS_FRAME 0xa10f0011u
enum {
    STATUS_TRIM_PITCH,      /* -32 to 32, positive for nose up */
    STATUS_TRIM_RUDDER,     /* the same, positive to the left */
    STATUS_CHAFF, STATUS_FLARES,        /* how many are left */
    STATUS_GUN_HIGH, STATUS_MASTER_ARM, STATUS_AUTOPILOT, STATUS_TACAN, STATUS_SAS, STATUS_ECM,
    STATUS_GEAR_DOWN,       /* where it goes, not where it is */
    STATUS_FLAPS,           /* the same, 0 for up to 3 */
    STATUS_HUD_MODE,        /* 0 off, 1 NAV, 2 CCIP, 3 PAVE */
    STATUS_RELEASE,         /* 0 jettison, 1 single, 2 pairs, 3 and 4 as a ripple */
    STATUS_RIPPLE, STATUS_INTERVAL,
    STATUS_RADAR_ALTITUDE,  /* or barometric */
    STATUS_MFD,             /* 0 off, 1 TV, 2 damage, 3 the page of its third button */
    STATUS_WORDS
};
enum { TRIM_LIMIT = 32 };

#endif
