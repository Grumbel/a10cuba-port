/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_VR_H
#define A10_VR_H

#include <SDL3/SDL.h>
#include "vr_protocol.h"
#include "model_gl.h"

enum vr_mirror { VR_MIRROR_2D = 0, VR_MIRROR_LEFT = 1, VR_MIRROR_RIGHT = 2,
                 VR_MIRROR_BOTH = VR_MIRROR_LEFT | VR_MIRROR_RIGHT };

/* The port's menu and the panels beside it (menu.h). */
enum { VR_MENU, VR_MENU_LEFT, VR_MENU_RIGHT, VR_MENU_BOTTOM, VR_MENU_COUNT };
enum { VR_MENU_WIDTH = 1440, VR_MENU_HEIGHT = 1080, VR_SIDE_WIDTH = 720, VR_BOTTOM_HEIGHT = 390 };

/* What the headset shows. All zero is the flight alone. */
struct vr_picture {
    SDL_Renderer *dialog;       /* this window picture on a screen in the room */
    float screen;               /* size of that screen, 1 is 2.4 m wide at 4:3 */
    int pointer;                /* draw the mouse pointer, in window pixels */
    float pointer_x, pointer_y;
    const uint32_t *menu[VR_MENU_COUNT];    /* RGBA, premultiplied, or null */
    unsigned revision[VR_MENU_COUNT];       /* another number for another picture */
    int only_worn;              /* "auto": nothing while the headset is off the head */
    void (*before_swap)(void);  /* the window is about to show a mirrored eye */
};

#ifdef A10_OPENXR
/* Start and end the session, any number of times. On failure SDL_GetError has
 * the reason and nothing is left open. */
int vr_open(SDL_Window *window, struct vr_mailbox *mailbox, const char *simulation, GlView *flight);
void vr_close(void);
void vr_set_mirror(enum vr_mirror mode);
/* Smooth edges, with the new renderer. */
void vr_set_smooth(int on);
void vr_recenter(void);
/* One headset frame. Returns 0 if the session failed or ended. */
int vr_frame(const struct vr_picture *picture);
/* Whether the last frame reached the headset, and whether someone wears it. */
int vr_shown(void);
int vr_worn(void);
/* Whether the runner has sent a pair since the session started, and that is for
 * the cockpit that is on now. */
int vr_has_scene(void);
/* The runner has ended: do not show its last pair in the next mission. */
void vr_forget_scene(void);
/* Both eyes side by side, for --vr-sim. Valid until the next call. */
SDL_Surface *vr_preview(const struct vr_picture *picture);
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
static inline void vr_close(void) {}
static inline void vr_set_mirror(enum vr_mirror mode) { (void)mode; }
static inline void vr_set_smooth(int on) { (void)on; }
static inline void vr_recenter(void) {}
static inline int vr_frame(const struct vr_picture *picture) { (void)picture; return 0; }
static inline int vr_shown(void) { return 0; }
static inline int vr_worn(void) { return 0; }
static inline int vr_has_scene(void) { return 0; }
static inline void vr_forget_scene(void) {}
static inline SDL_Surface *vr_preview(const struct vr_picture *picture) { (void)picture; return NULL; }
#endif
#endif
