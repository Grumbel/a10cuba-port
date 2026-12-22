/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_VR_H
#define A10_VR_H

#include <SDL3/SDL.h>
#include "vr_protocol.h"
#include "model_gl.h"

enum vr_mirror { VR_MIRROR_2D = 0, VR_MIRROR_LEFT = 1, VR_MIRROR_RIGHT = 2,
                 VR_MIRROR_BOTH = VR_MIRROR_LEFT | VR_MIRROR_RIGHT };

#ifdef A10_OPENXR
int vr_open(SDL_Window *window, struct vr_mailbox *mailbox, const char *simulation, GlView *flight);
void vr_set_mirror(enum vr_mirror mode);
void vr_recenter(void);
int vr_frame(SDL_Renderer *dialog);
SDL_Surface *vr_preview(void);
void vr_close(void);
#else
static inline int vr_open(SDL_Window *window, struct vr_mailbox *mailbox,
                          const char *simulation, GlView *flight)
{
    (void)window;
    (void)mailbox;
    (void)simulation;
    (void)flight;
    return SDL_SetError("This host was built without OpenXR support");
}
static inline void vr_set_mirror(enum vr_mirror mode) { (void)mode; }
static inline void vr_recenter(void) {}
static inline int vr_frame(SDL_Renderer *dialog) { (void)dialog; return 0; }
static inline SDL_Surface *vr_preview(void) { return NULL; }
static inline void vr_close(void) {}
#endif
#endif
