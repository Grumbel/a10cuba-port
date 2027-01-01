/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_STATUS_NOTICE_H
#define A10_STATUS_NOTICE_H

#include "status_frame.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Puts what the pilot has changed into words. No SDL here; flight.c feeds it. */

struct status_notice {
    bool known, shift;
    uint32_t aircraft;
    int32_t now[STATUS_WORDS];
    uint64_t fresh[STATUS_WORDS];       /* until when it is news, in milliseconds */
};

/* What is different in a STATUS_FRAME, with what has changed just before: the
 * autopilot also raises the flaps, one step later. TIME is in milliseconds. False if there is nothing to say, as for
 * the first one and for another aircraft. */
bool status_notice_take(struct status_notice *s, uint32_t aircraft, const int32_t words[STATUS_WORDS],
                        uint64_t time, char *text, size_t size);
/* A key of the game that cannot change anything, as chaff without any left. */
bool status_notice_key(struct status_notice *s, unsigned vk, bool down, char *text, size_t size);

#endif
