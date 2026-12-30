/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "app_hooks.h"

static void present(SDL_Renderer *renderer)
{
    SDL_RenderPresent(renderer);
    SDL_Delay(10);
}

static void stay(void) {}

struct app_hooks app_hooks = {SDL_PollEvent, present, stay, false, false};
