/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PANEL_FRAME_H
#define A10_PANEL_FRAME_H

#include "vr_protocol.h"

/* With OPTION_COCKPIT the runner sends what the instruments show before each
 * frame with a scene that has a panel: {PANEL_FRAME, words, needles} and that
 * many words. They are PANEL_HEAD words and the needles (struct vr_needle). */
#define PANEL_FRAME 0xa10f0008u
enum { PANEL_COLUMNS, PANEL_ROWS,       /* of the art for this size of the screen */
       PANEL_DOWN,      /* the row of the panel at the top of the largest view,
                         * less where that view begins (pe32_panel.h) */
       PANEL_SHAKE,     /* right | down << 16, how far stall and gun have moved the
                         * view in this frame. The panel stays where it is */
       PANEL_GLASS,     /* whether the HUD has its glass */
       PANEL_SWITCHES,  /* shorts */
       PANEL_HORIZON = PANEL_SWITCHES + VR_SWITCHES / 2,    /* shorts */
       PANEL_DRUMS = PANEL_HORIZON + VR_HORIZON / 2,
       PANEL_CONTROLS = PANEL_DRUMS + VR_DRUMS,             /* shorts */
       PANEL_LAMPS = PANEL_CONTROLS + VR_CONTROLS / 2,      /* struct vr_lamps */
       PANEL_CONTACTS = PANEL_LAMPS + sizeof(struct vr_lamps) / 4,      /* struct vr_contact */
       PANEL_HEAD = PANEL_CONTACTS + VR_CONTACTS * sizeof(struct vr_contact) / 4 };
enum { PANEL_WORD_LIMIT = PANEL_HEAD + 3 * VR_NEEDLES };

#endif
