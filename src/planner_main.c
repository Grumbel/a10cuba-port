/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* The Tactical Map as a program of its own, for any mission database. */
#include "planner.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { EXIT_FLY = 10 };

static void usage(const char *name)
{
    printf("Usage: %s FILE.db [-o PLAN.db] [OPTIONS]\n"
           "Edit the flight paths of a mission database on a tactical map.\n"
           "  -o FILE           write the plan here (default: plan.db)\n"
           "  --terrain FILE    terrain database (default: found next to FILE.db)\n"
           "  --mission N|NAME  start with this mission: its position in the file\n"
           "                    (1 is the first) or a name such as miss0\n"
           "  --unit NAME       select this unit, for example cuba0g21\n"
           "  --all             show enemy units that are not discovered yet\n"
           "  --size WxH        window size (default 1280x800)\n"
           "  --limit N         offer only the first N missions\n"
           "  --mission-file F  write the position of the mission to fly\n"
           "  --input FILE      replay clicks and keys (for tests)\n"
           "  --snapshot FILE   save a BMP and exit\n"
           "Exits with status %d after the Fly button.\n", name, EXIT_FLY);
}

int main(int argc, char **argv)
{
    struct planner_options o = {0};
    const char *mission_file = NULL;
    int width = 1280, height = 800;
    SDL_Window *window;
    SDL_Renderer *renderer;
    for (int i = 1; i < argc; ++i) {
        const char *next = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage(argv[0]);
            return 0;
        } else if (!strcmp(argv[i], "--all")) {
            o.all = true;
        } else if (argv[i][0] != '-' && !o.file) {
            o.file = argv[i];
        } else if (next && !strcmp(argv[i], "-o")) {
            o.output = argv[++i];
        } else if (next && !strcmp(argv[i], "--terrain")) {
            o.terrain = argv[++i];
        } else if (next && !strcmp(argv[i], "--mission")) {
            o.mission = argv[++i];
        } else if (next && !strcmp(argv[i], "--unit")) {
            o.unit = argv[++i];
        } else if (next && !strcmp(argv[i], "--limit") && atoi(next) > 0) {
            o.limit = atoi(argv[++i]);
        } else if (next && !strcmp(argv[i], "--mission-file")) {
            mission_file = argv[++i];
        } else if (next && !strcmp(argv[i], "--input")) {
            o.input = argv[++i];
        } else if (next && !strcmp(argv[i], "--snapshot")) {
            o.snapshot = argv[++i];
        } else if (next && !strcmp(argv[i], "--size") &&
                   sscanf(next, "%dx%d", &width, &height) == 2 &&
                   width >= 640 && height >= 400 && width <= 8192 && height <= 8192) {
            ++i;
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    if (!o.file) {
        usage(argv[0]);
        return 2;
    }
    /* The window is hidden for scripted runs. */
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD) ||
        !SDL_CreateWindowAndRenderer("A-10 Tactical Map", width, height, SDL_WINDOW_RESIZABLE |
                                     (o.snapshot || o.input ? SDL_WINDOW_HIDDEN : 0),
                                     &window, &renderer)) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);
    int pads = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&pads);
    for (int i = 0; ids && i < pads; ++i) SDL_OpenGamepad(ids[i]);
    SDL_free(ids);
    int mission = planner_run(renderer, &o);
    if (mission > 0 && mission_file) {
        FILE *fp = fopen(mission_file, "w");
        if (!fp || fprintf(fp, "%d\n", mission) < 0 || fclose(fp) != 0) {
            fprintf(stderr, "cannot write %s\n", mission_file);
            mission = -1;
        }
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return mission > 0 ? EXIT_FLY : mission < 0 ? 1 : 0;
}
