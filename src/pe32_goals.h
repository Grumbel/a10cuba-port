/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PE32_GOALS_H
#define A10_PE32_GOALS_H

#include "pe32_win32.h"

/* Fill in LIVE_SCENARIO and what follows it in the head of a report
 * (live_map.h). IMAGE is the loaded A10Sim.dll with a running mission. */
void pe32_goals_report(pe32_u8 *image, pe32_u32 *head);

#endif
