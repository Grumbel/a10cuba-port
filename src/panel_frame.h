/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PANEL_FRAME_H
#define A10_PANEL_FRAME_H

#include "vr_protocol.h"

/* With OPTION_COCKPIT the runner sends the whole instrument panel before each
 * frame with a scene that has one: {PANEL_FRAME, words, needles} and that many
 * words. They begin with PANEL_HEAD words, the needles (struct vr_needle) and
 * a bit for each row, the first one low, that is set if the row follows. Such
 * a row has its pixels and then its mask (live_frame.h). The others are as in
 * the last message; the first one after the option has all of them. */
#define PANEL_FRAME 0xa10f0008u
enum { PANEL_COLUMNS, PANEL_ROWS,
       PANEL_DOWN,      /* the row of the panel at the top of the largest view,
                         * less where that view begins (pe32_panel.h) */
       PANEL_SWITCHES,  /* shorts */
       PANEL_HORIZON = PANEL_SWITCHES + VR_SWITCHES / 2,    /* 4 shorts */
       PANEL_DRUMS = PANEL_HORIZON + 2,
       PANEL_CONTROLS = PANEL_DRUMS + VR_DRUMS,             /* shorts */
       PANEL_LAMPS = PANEL_CONTROLS + VR_CONTROLS / 2,      /* struct vr_lamps */
       PANEL_CONTACTS = PANEL_LAMPS + sizeof(struct vr_lamps) / 4,      /* struct vr_contact */
       PANEL_HEAD = PANEL_CONTACTS + VR_CONTACTS * sizeof(struct vr_contact) / 4 };
enum { PANEL_WORD_LIMIT = PANEL_HEAD + 3 * VR_NEEDLES + (VR_PANEL_HEIGHT + 31) / 32 +
                          VR_WIDTH / 2 * VR_PANEL_HEIGHT };

#endif
