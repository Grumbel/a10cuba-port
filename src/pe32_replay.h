/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PE32_REPLAY_H
#define A10_PE32_REPLAY_H

#include "replay_log.h"

#include <stdint.h>

/* Records a flight, or replays one, for the i386 runner. IMAGE is
 * A10Cuba.exe and SIM A10Sim.dll, with the hooks for the headset. Returns -1,
 * and changes nothing, if they are not the known ones. */
int pe32_replay_install(uint8_t *image, uint32_t size, uint8_t *sim, uint32_t sim_size);
/* Where to put the entries of a replay; then their number. */
uint32_t *pe32_replay_buffer(void);
void pe32_replay_play(uint32_t entries);

/* Before the simulator's frame: queue the orders of a replay. */
void pe32_replay_orders(void);
/* An order is about to be carried out. */
void pe32_replay_order(const uint32_t record[4]);
/* The width of the 3D view is part of a flight: the simulator updates what is in
 * view differently. Tell of a new one; or get it for this step, or 0. */
void pe32_replay_set_width(uint32_t width);
uint32_t pe32_replay_width(void);
int pe32_replay_playing(void);
/* After the frame. IMAGE is A10Sim.dll. Returns the message for the host, whose
 * entries follow at *ENTRIES, or null. */
const uint32_t *pe32_replay_step(uint8_t *image, const uint32_t **entries, uint32_t *count);
/* The host may have entries of another future. */
void pe32_replay_loaded(void);

#endif
