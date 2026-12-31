/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PE32_MAP_H
#define A10_PE32_MAP_H

#include "live_map.h"

#include <stdint.h>

/* The simulator's end of live_map.h, for the i386 runner. */

/* Keep an INPUT_LIVE_* record until the next frame, or OPTION_MAP: replays need
 * it between the same two steps. */
void pe32_map_record(const uint32_t record[4]);
int pe32_map_full(void);
/* The simulation is an earlier one, and the host knows nothing about it. */
void pe32_map_loaded(void);
/* Before the simulator's frame: carry out the orders. IMAGE is A10Sim.dll. */
void pe32_map_orders(uint8_t *image);
/* A number that differs if any unit does, for replays. */
uint32_t pe32_map_sum(uint8_t *image);
/* After it: a report of SIZE words after its three words of header, or null. */
const uint32_t *pe32_map_report(uint8_t *image, uint32_t *size);

#endif
