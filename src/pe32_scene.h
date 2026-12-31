/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_PE32_SCENE_H
#define A10_PE32_SCENE_H

#include <stdint.h>

#include "scene_frame.h"

/* The simulator's end of scene_frame.h, for the i386 runner. */

/* The host is new and has no meshes. */
void pe32_scene_reset(void);
/* The game draws the cockpit's shell OBJECT with the camera AXES (rows, Q14).
 * The next pe32_scene_read adds it. One is for the DESKTOP, one for a headset. */
void pe32_scene_shell(const uint8_t *object, const uint8_t *axes, int desktop);
/* Read the world of A10Sim.dll at IMAGE as CAMERA has just drawn it into
 * PIXMAP for the cockpit VIEW. TV is the second window of that or null. */
void pe32_scene_read(uint8_t *image, const uint8_t *view, const uint8_t *tv, const uint8_t *camera,
                     const uint8_t *pixmap);
/* Whether the next message has the marks of the head-up display. */
int pe32_scene_has_hud(void);
/* The message with what was read, or null if there is none. Only once. */
const uint32_t *pe32_scene_message(uint32_t *size);

#endif
