/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_REPLAY_LOG_H
#define A10_REPLAY_LOG_H

/* What a flight depends on besides mission and weapons, as entries of
 * REPLAY_WORDS 32-bit words {step, kind, a, b, c}. The runner keeps the log and
 * sends new entries after each step of the simulator; for a replay it gets them
 * from --replay-fd. docs/recordings.md. No SDL or libc here. */
enum { REPLAY_WORDS = 5, REPLAY_HEAD = 6, REPLAY_LIMIT = 200000, REPLAY_CHECK_STEPS = 100,
       REPLAY_STEPS_PER_SECOND = 20 };

/* Kinds below these are records of host_input.h: the map, and its orders. */
enum replay_kind {
    REPLAY_INPUT = 32,      /* the 12 bytes of the input device from here on */
    REPLAY_CHECK = 33,      /* a: sum over all units after the step */
    REPLAY_SEED = 34,       /* a: the time at the start, for the random numbers */
    REPLAY_WIDTH = 35       /* a: columns of the 3D view from here on */
};

/* From the runner: {REPLAY_MESSAGE, entries, whether the replay has differed,
 * steps so far, number of the first entry, 1 for a mission won or -1 for one
 * lost}, then the entries. They replace what
 * the host has from that number on, which is 0 after a saved state is loaded. */
#define REPLAY_MESSAGE 0xa10f0009u

#endif
