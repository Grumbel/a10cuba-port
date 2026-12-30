/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_APP_HOOKS_H
#define A10_APP_HOOKS_H

#include <SDL3/SDL.h>

/* How the screens (mission list, map, ...) get events and show pictures. In
 * the game app.c adds the port's menu, the headset and scripts; a program
 * with a single screen uses plain SDL. */
struct app_hooks {
    /* The next event, or false. After SDL_EVENT_QUIT a screen must return. */
    bool (*poll)(SDL_Event *event);
    /* Show the picture drawn so far and wait a moment. */
    void (*present)(SDL_Renderer *renderer);
    /* The screen has something to save and wants another SDL_EVENT_QUIT. */
    void (*stay)(void);
    /* The left stick moves a pointer instead of choosing in a list. */
    bool free_stick;
    /* Seen from a distance, in the headset. */
    bool large_text;
};

extern struct app_hooks app_hooks;

#endif
