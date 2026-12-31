/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_MODEL_GL_H
#define A10_MODEL_GL_H

#include "db_mesh.h"

#include <SDL3/SDL.h>

/* Hardware path for the model viewer. The context is OpenGL ES 2 when the
   driver can create one, otherwise desktop OpenGL 3.3 core. Shaders stay
   inside the ES 2 subset either way. */

typedef struct GlView GlView;
typedef enum { PASS_DEPTH, PASS_COLOUR, PASS_WIRE, PASS_POINTS } DrawPass;

/* Coplanar depth tolerance in pixels along the steepest depth gradient. */
#define DEPTH_SLOPE_FACTOR 0.01f

GlView *gl_view_open(const char *title, int width, int height, int hidden);
/* Use a separate desktop GL context on the SDL host's existing window. */
GlView *gl_flight_open(SDL_Window *window, bool compatibility);
SDL_GLContext gl_view_context(const GlView *view);
/* Render into the current colour/depth framebuffer, top row at v=0. */
int gl_flight_eye(GlView *view, int width, int height, const unsigned char *palette,
                  const uint32_t *words, unsigned count);
/* PIXELS and MASK can be null if nothing of them would show over the scene.
 * REVISION tells them from those of the last call. */
int gl_flight_present(GlView *view, const SDL_FRect *dest, int width, int height,
                      const unsigned char *palette, const unsigned char *pixels,
                      const unsigned char *mask, unsigned revision, unsigned tint,
                      const uint32_t *words, unsigned count, const char *snapshot);
/* The world (scene_frame.h) without the message's three words. The next
 * frames show it in place of the stream's polygons while it is in use. */
int gl_flight_scene(GlView *view, const uint32_t *words, unsigned count);
void gl_flight_use_scene(GlView *view, bool on);
bool gl_flight_has_scene(const GlView *view);
/* An eye in the space of the seat, which is the game's camera: the rows of its
 * axes (right, up, forward), its place in world units, and the tangents. */
typedef struct {
    float axes[9], offset[3];
    float left, right, down, up;
} GlEye;
/* Move the scene to the present, between the last two steps of the simulator.
 * It is for all that follows until the next gl_flight_scene. */
void gl_flight_scene_now(GlView *view);
/* Draw the scene and the cockpit's shell over what is in the current
 * framebuffer, which needs a depth buffer. */
int gl_flight_scene_eye(GlView *view, int width, const GlEye *eye);
/* What the instruments show. The middle column of the game's art is ahead and
 * its first row is TOP pixels above the eye at a distance of FOCAL. They are
 * for a cockpit in 3D, which takes the place of the shell while ON. */
typedef struct {
    bool window;                /* for gl_flight_present: the panel does not lean, so that all is
                                 * where the game expects the mouse */
    bool still;                 /* needles do not turn slowly */
    int width, height, top, focal;
    int shake[2];               /* for the window: how far right and down the view is off TOP, in
                                 * a stall for example */
    bool glass;                 /* of the HUD. Smaller art can be without it */
    /* As in vr_protocol.h. */
    const struct vr_needle *needles;
    int needle_count;
    uint32_t needle_colour;
    const short *switches;      /* VR_SWITCHES of them */
    const short *horizon;       /* 4, as in vr_protocol.h */
    const short *controls;      /* VR_CONTROLS of them */
    const struct vr_lamps *lamps;
    const struct vr_contact *contacts;          /* VR_CONTACTS of them */
    uint32_t contact_colour[2]; /* others, and those that have fired */
    const int *drums;           /* VR_DRUMS of them */
    uint32_t sky, ground;       /* colours of that */
} GlPanel;
void gl_flight_panel(GlView *view, const GlPanel *panel);
void gl_flight_cockpit(GlView *view, bool on);
/* Whether all behind the glass of the HUD has the colours of an infrared
 * Maverick. They include what the glass takes away. */
bool gl_flight_infrared(const GlView *view);
bool gl_flight_has_cockpit(const GlView *view);
/* The same in the window, which has a panel of its own. */
void gl_flight_window_cockpit(GlView *view, bool on);
/* Whether the scene has shadows of everything instead of the game's flat ones. */
void gl_flight_shadows(GlView *view, bool on);
/* Draw the picture of the small screen for the present time, before the eyes.
 * True if it belongs over the game's panel, which has nothing there: left from
 * the middle, top, width and height in its pixels, and what is cut off the
 * corners. The first row of the texture is the lowest one. */
bool gl_flight_tv(GlView *view, unsigned *texture, float place[4], float *corner);
/* The marks of the head-up display, blended over that. The matrix, in columns,
 * takes a direction (right, up, 1) from the seat to the screen. GLASS is how
 * much the instruments are moved for this eye, in distances to them. */
void gl_flight_hud_eye(GlView *view, const float matrix[16], const float glass[3],
                       const unsigned char *palette);
/* Pictures over the flight, premultiplied RGBA with its place in window
 * pixels. They are drawn by gl_flight_present until count is 0. */
typedef struct {
    const uint32_t *pixels;
    int width, height;
    unsigned revision;          /* another number for another picture, from 1 */
    SDL_FRect dest;
} GlOverlay;
void gl_flight_overlay(GlView *view, const GlOverlay *overlays, int count);
/* Draw them on the window at once, in the view's context. */
void gl_flight_draw_overlay(GlView *view);
/* Hand over the next picture of the window, RGBA bytes, before anything is
 * drawn over it. */
void gl_flight_capture(GlView *view, void (*done)(const uint32_t *pixels, int width, int height));
/* Save the window's back buffer as a BMP. */
int gl_flight_save(GlView *view, const char *path);
void gl_view_destroy(GlView *view);
SDL_Window *gl_view_window(const GlView *view);
const char *gl_view_name(const GlView *view);
const char *gl_view_detail(const GlView *view);

/* epoch changes when the mesh data changes. mvp is column-major. */
int gl_view_begin(GlView *view, const Scene *scene, int epoch, int width, int height,
                  Vec3 lamp, bool cull, bool wire);
void gl_view_pass(GlView *view, DrawPass pass);
void gl_view_instance(GlView *view, int mesh, const float mvp[16],
                      Vec3 right, Vec3 up, Vec3 forward, DrawPass pass, bool grounded);
int gl_view_end(GlView *view);
int gl_view_read(const GlView *view, unsigned char *pix, int width, int height);
int gl_view_present(GlView *view, const char *status, const char *help);

#endif
