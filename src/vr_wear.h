/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_VR_WEAR_H
#define A10_VR_WEAR_H

/* SteamVR's proximity sensor. A second client in the process of the OpenXR
 * session would end that session, so a side process reads it: this program
 * again, started as "a10-sdl-host --openvr-wear". */
void vr_wear_start(void);
void vr_wear_stop(void);
/* 1 worn, 0 not worn, -1 unknown. */
int vr_wear_poll(void);

/* The side process. Returns its exit status. */
int vr_wear_report(void);

#endif
