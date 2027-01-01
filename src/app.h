/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_APP_H
#define A10_APP_H

#include "menu.h"
#include "model_gl.h"
#include "settings.h"
#include "vr.h"

#include <SDL3/SDL.h>

/* One window for everything: start menu, Tactical Map, the game's lists and
 * the flight. This part owns the window, the port's menu, the headset, the
 * sound device, gamepads and scripted input. The screens reach it through
 * app_hooks.h, the flight directly. */

/* Where to go next. Anything but APP_GO_ON makes the current screen return. */
enum app_request { APP_GO_ON, APP_QUIT, APP_START, APP_PLAN, APP_RESTART,
                   APP_LOAD /* app.load_state; the flight sees to it */ };

struct app {
    SDL_Window *window;
    SDL_Renderer *renderer;
    GlView *gl;                 /* null without OpenGL 3.3 */
    struct vr_mailbox *mailbox; /* shared with the runner, or null */
    int mailbox_fd;
    SDL_AudioStream *audio;
    struct settings settings;
    struct menu menu;
    const char *simulation;     /* --vr-sim: poses instead of a runtime */
    enum app_request request;
    bool open_map, to_cockpit;  /* asked for in the menu, for the flight */
    int save_state;             /* the same: SAVE_NEW, SAVE_QUICK, a process to replace, or 0 */
    int load_state;             /* its process */
    bool busy;                  /* a script waits */
    bool failed;                /* a script had an error */
    const char *snapshot;       /* save the next window picture here */
    const char *eyes;           /* the same for both eyes of --vr-sim */

    /* Set by the flight. Without redraw the menu lies over a still picture. */
    void (*menu_opened)(bool open);
    void (*redraw)(void);
    void (*remove_state)(int process);
};

enum { SAVE_NEW = -1, SAVE_QUICK = -2 };

extern struct app app;

struct app_options {
    bool fullscreen, opengl, original, scene, cockpit, flat_cockpit, shadows, flat_shadows, no_vr;
    int width, height;          /* window size, 0: from the settings */
    int fallback_width, fallback_height;
    const char *script;
};

/* Settings must be loaded. OPENGL insists on it; otherwise the game's own
 * picture is used if OpenGL is missing. */
bool app_open(const struct app_options *options);
void app_close(void);

/* Switch the headset. On failure the mode stays and SDL_GetError says why. */
bool app_set_headset(enum headset mode);
/* Whether the flight has to prepare pictures for the headset. */
bool app_headset_on(void);
/* A frame of the flight or a screen; adds the menu. Call it once per loop
 * while the headset is on. */
void app_headset_frame(SDL_Renderer *dialog);
/* Whether the window shows an eye instead of the ordinary picture. */
bool app_window_mirrors(void);
/* Whether a script presses the keys, for pictures that are always the same. */
bool app_has_script(void);

/* Show a line of text for a moment, over the flight. */
void app_notice(const char *text);
/* Whether LB and RB are held, all the time during the flight. */
void app_pad_help(bool lb, bool rb);
/* Open the port's menu if it was asked for. For the flight's loop. */
void app_run_menu(void);
/* Open it at the next app_run_menu. */
void app_want_menu(void);
/* The pictures over the window: the menu with its panels, or notices and help. */
enum { APP_OVERLAYS = 4 };
int app_overlays(GlOverlay out[APP_OVERLAYS]);
void app_draw_overlays(void);   /* with the SDL renderer */
/* Save app.snapshot, if any, from the SDL renderer before it is shown. */
void app_save_snapshot(void);
/* After each picture in the window: scripts count these. */
void app_shown(void);
/* The size the next mission is laid out for, in window pixels. */
void app_flight_size(int *width, int *height);

#endif
