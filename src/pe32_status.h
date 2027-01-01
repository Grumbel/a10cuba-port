/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PE32_STATUS_H
#define A10_PE32_STATUS_H

#include <stdint.h>

/* After a step of the simulator: a STATUS_FRAME message (status_frame.h) of SIZE
 * words if the player's aircraft has other settings than in the last one, or
 * null. IMAGE is A10Sim.dll. */
const uint32_t *pe32_status_step(const uint8_t *image, uint32_t *size);
/* The host knows nothing about this simulation. */
void pe32_status_loaded(void);

#endif
