/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* The game as the player sees it: start screen, Tactical Map and flight in one
 * window (app.h). scripts/a10cuba.sh finds the files and starts this. */

#include "arenas.h"
#include "app.h"
#include "app_hooks.h"
#include "debrief.h"
#include "flight.h"
#include "game_files.h"
#include "loadout.h"
#include "mission_goals.h"
#include "planner.h"
#include "replays.h"
#include "screen_tiers.h"
#include "start_menu.h"
#include "stereo.h"
#include "ui_layout.h"
#include "ui_screens.h"
#include "user_dirs.h"
#include "vr_wear.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TRAINING = 4, CAMPAIGN = 12,
       TRAINING_FIRST = 18 };   /* their place in CubaTrainingModels.db */

static int usage(const char *program, int status)
{
    fprintf(status ? stderr : stdout,
            "Usage: %s [OPTIONS]\n"
            "Plays the original A-10 Cuba! (A10Cuba.exe, A10Sim.dll) in the i386\n"
            "runner and shows it in an SDL window. The a10cuba launcher\n"
            "(nix run .#a10cuba) prepares the game files and starts this program;\n"
            "it passes these options on.\n"
            "\n"
            "Pause, Alt+M or Start on a gamepad opens the menu with settings, the\n"
            "headset and the way to other missions. Alt+T opens the map of the\n"
            "running mission, Alt+S is a quick save and Alt+L goes back to it.\n"
            "\n"
            "Display:\n"
            "  --fullscreen       fill the desktop at its aspect ratio (Alt+Enter)\n"
            "  --screen auto|WxH  window size (auto: as last time, or --scale)\n"
            "                     Resize in flight to change the 3D view. The\n"
            "                     cockpit stays centred at the art resolution\n"
            "                     chosen for the mission (480, 624, 768 or 870\n"
            "                     lines). The game supports up to 2040 columns.\n"
            "  --scale N          window size 640x480 * N (default 2)\n"
            "  --new-renderer     draw the world from its meshes in OpenGL 3.3 (default\n"
            "                     where available)\n"
            "  --cockpit-3d       the cockpit in 3D, with the new renderer (default)\n"
            "  --cockpit-2d       the game's own cockpit in the window\n"
            "  --shadows          true shadows, with the new renderer (default)\n"
            "  --flat-shadows     the game's own, the outline of an aircraft from above\n"
            "  --opengl           draw the polygons that the game selects in OpenGL\n"
            "  --original         the game's own 3D view\n"
            "  --stereo           side-by-side views (default 1280x480, scale 1)\n"
            "                     --screen sets the whole window, both eyes together\n"
            "  --eye-offset N     enable stereo with -128 to 128 camera units per eye\n"
            "                     (default 16, negative for cross-eye, 0 to compare)\n"
            "\n"
            "Headset (OpenXR), also in the menu:\n"
            "  --vr               start with the headset on. Ctrl+R recenters\n"
            "  --vr-auto          the same, showing nothing while it is not worn\n"
            "  --vr-mirror MODE   what the window shows: left, right, both, or 2d\n"
            "                     for the flat cockpit. Ctrl+M cycles\n"
            "  --vr-sim Y,P,R[,WxH][@X,Y,Z]  preview yaw,pitch,roll in degrees without a\n"
            "                     headset, with the head X cm right, Y up and Z back\n"
            "                     optional size per eye, default 864x864, maximum 4096x4096\n"
            "\n"
            "Game:\n"
            "  --game-dir DIR     directory with A10Cuba.exe and A10Sim.dll\n"
            "                     (default $A10_CUBA_DATA_DIR or ./data/disc/A-10Cuba)\n"
            "  --mission N        start mission N right away (1-16: 4 training\n"
            "                     missions, then 12; 17-20: the network arenas,\n"
            "                     alone). With --theater from 1. Without it the\n"
            "                     start screen comes first\n"
            "  --theater NAME     Mac missions: germany, redflag or quickstart\n"
            "  --plan             edit the flight paths first\n"
            "  --plan-new         the same, from the original paths\n"
            "  --replay FILE      show a recorded flight\n"
            "  --ui-dir DIR       bitmaps for the weapons screen and the in-flight map\n"
            "                     (default $A10_CUBA_UI_DIR)\n"
            "  --data DIR         unpacked games, for the start screen, theaters\n"
            "                     and plans\n"
            "  --importer FILE    a10import.py, to add game files\n"
            "  --find DIR         folder to search for game files, repeatable\n"
            "  --config-dir DIR   settings (default $XDG_CONFIG_HOME/a10cuba)\n"
            "  --show-paths       print the directories and exit\n"
            "\n"
            "Development:\n"
            "  --runner PATH      i386 runner (default $A10_PE32_NATIVE_BIN or\n"
            "                     ./build/a10-pe32-native)\n"
            "  --qemu, --no-qemu  always or never run the runner under qemu-i386\n"
            "                     (default: if the kernel has no 32-bit programs)\n"
            "  --max-frames N     quit after N frames. Settings are not used\n"
            "  --snapshot FILE    save the last frame as BMP\n"
            "  --script FILE      play input from a file (src/app.c)\n"
            "  -h, --help         show this help\n"
            "\n"
            "Examples:\n"
            "  %s --fullscreen\n"
            "  %s --screen 1920x1080 --mission 1\n",
            program, program, program);
    return status;
}

/* What to fly. */
static struct {
    const char *data, *game_dir, *importer;
    const char *find[17];
    int folders;
    const char *theater;        /* null for A-10 Cuba! */
    int mission;                /* list entry from 1, 0: not chosen yet */
    bool plan, plan_new;
    char problem[256];          /* why it cannot be flown, or empty */
    char derived[4096], theater_dir[4096], plan_file[4096], ui_dir[4096], replay_file[4096];
    const char *bitmaps;        /* the directory of A-10 Cuba!'s, or null */
    const char *replay;         /* a file to show instead of a flight, or null */
} game;

static bool exists(const char *path)
{
    return SDL_GetPathInfo(path, NULL);
}

/* The directory of the chosen game; a theater gets a copy with its own
 * databases. Null, with game.problem, if that fails. */
static const char *prepare_game(void)
{
    if (!game.theater) return game.game_dir;
    snprintf(game.theater_dir, sizeof game.theater_dir, "%s/theaters/%s", game.data, game.theater);
    snprintf(game.derived, sizeof game.derived, "%s/flown-%s", game.data, game.theater);
    if (!game_files_derive(game.game_dir, game.derived)) goto failed;
    static const char *const names[] = {"CubaModels.db", "CubaTerrain.db"};
    for (int i = 0; i < 2; ++i) {
        char file[4096];
        SDL_snprintf(file, sizeof file, "%s/%s", game.theater_dir, names[i]);
        if (!game_files_replace(file, game.derived, names[i])) goto failed;
    }
    return game.derived;
failed:
    snprintf(game.problem, sizeof game.problem, "The missions of %s cannot be prepared in %.200s.",
             game.theater, game.data);
    return NULL;
}

/* Missions of the theater, one title per line. */
static int count_missions(void)
{
    char path[4096];
    int count = 0;
    if (!game.theater) return CAMPAIGN;
    snprintf(path, sizeof path, "%s/theaters/%s/titles.txt", game.data, game.theater);
    char *text = SDL_LoadFile(path, NULL);
    for (const char *p = text; p && *p; ++p) count += *p == '\n';
    SDL_free(text);
    return count;
}

/* What the lists call it. MISSION counts from 1 with the training missions. */
static void mission_title(int mission, char *text, size_t size)
{
    char path[4096];
    snprintf(text, size, "%s", start_menu_title(mission));
    if (!game.theater || mission <= TRAINING) return;
    snprintf(path, sizeof path, "%s/theaters/%s/titles.txt", game.data, game.theater);
    char *titles = SDL_LoadFile(path, NULL), *line = titles;
    for (int i = TRAINING + 1; line && i < mission; ++i)
        if ((line = strchr(line, '\n'))) ++line;
    if (line) snprintf(text, size, "%d %.*s", mission - TRAINING, (int)strcspn(line, "\n"), line);
    SDL_free(titles);
}

static char *mission_briefing(int mission)
{
    return start_menu_briefing(game.data, game.bitmaps, game.theater,
                               game.theater ? mission - TRAINING : mission);
}

/* The Tactical Map. Returns the directory to fly, or null when left or, with
 * game.problem, failed. */
static const char *plan_game(const char *base)
{
    char source[4096], terrain[4096], planned[4096], mission[16];
    /* The training missions of the disc have a database of their own. */
    const bool training = !game.theater && game.mission >= 1 && game.mission <= TRAINING;
    const char *name = training ? "training" : game.theater ? game.theater : "";
    const char *dash = *name ? "-" : "";
    const char *models = training ? "CubaTrainingModels.db" : "CubaModels.db";
    const int offset = training ? -TRAINING_FIRST : TRAINING;   /* place to list entry */
    snprintf(game.plan_file, sizeof game.plan_file, "%s/plan%s%s.db", game.data, dash, name);
    snprintf(source, sizeof source, "%s/Missions/%s", base, models);
    snprintf(terrain, sizeof terrain, "%s/Missions/%s", base,
             training ? "CubaTrainingTerrain.db" : "CubaTerrain.db");
    snprintf(mission, sizeof mission, "%d", game.mission - offset);
    struct planner_options o = {
        .file = !game.plan_new && exists(game.plan_file) ? game.plan_file : source,
        .output = game.plan_file, .terrain = terrain, .limit = training ? TRAINING : count_missions(),
        .first = training ? TRAINING_FIRST : 0, .kind = training ? "Training" : NULL,
        .briefing = mission_briefing, .briefing_offset = offset,
        .mission = game.mission > offset ? mission : NULL};
    game.plan_new = false;
    int chosen = planner_run(app.renderer, &o);
    if (chosen < 0)
        snprintf(game.problem, sizeof game.problem, "The flight paths in %.200s cannot be read.", o.file);
    if (chosen <= 0) return NULL;
    game.mission = chosen + offset;
    snprintf(planned, sizeof planned, "%s/planned%s%s", game.data, dash, name);
    if (!game_files_derive(base, planned) ||
        !game_files_replace(game.plan_file, planned, models)) {
        snprintf(game.problem, sizeof game.problem, "The plan cannot be copied to %.200s.", planned);
        return NULL;
    }
    snprintf(game.derived, sizeof game.derived, "%s", planned);
    return game.derived;
}

/* Show a recorded flight, in the game it was flown in. */
static bool show_replay(struct flight_options *flight)
{
    static struct replay replay;
    const char *theater = game.theater;
    const int mission = game.mission;
    int flown;
    bool ok = replay_load(game.replay, &replay);
    if (!ok) SDL_strlcpy(game.problem, SDL_GetError(), sizeof game.problem);
    game.theater = *replay.theater ? replay.theater : NULL;
    game.mission = replay.mission;
    if (ok && game.theater && !game.data) {
        snprintf(game.problem, sizeof game.problem, "A replay from %s needs --data.", game.theater);
        ok = false;
    }
    const char *directory = ok ? prepare_game() : NULL;
    if (directory && replay.planned) {
        char plan[4200], target[4096];
        const char *models = !game.theater && game.mission <= TRAINING ? "CubaTrainingModels.db"
                                                                       : "CubaModels.db";
        replay_plan_file(&replay, plan, sizeof plan);
        snprintf(target, sizeof target, "%s/replayed", game.data ? game.data : ".");
        if (!game.data || !game_files_derive(directory, target) ||
            !game_files_replace(plan, target, models)) {
            snprintf(game.problem, sizeof game.problem, "The flight paths of the replay are missing.");
            directory = NULL;
        } else {
            snprintf(game.derived, sizeof game.derived, "%s", target);
            directory = game.derived;
        }
    }
    ok = directory != NULL;
    if (ok) {
        flight->game_dir = directory;
        flight->mission = game.mission;
        flight->loadout = replay.has_loadout ? &replay.loadout : NULL;
        flight->record = NULL;
        flight->replay = &replay.log;
        flight->summary = NULL;
        app.request = APP_GO_ON;
        app.menu.can_plan = false;
        ok = flight_run(flight, &flown);
        flight->replay = NULL;
        app.menu.can_plan = game.data != NULL;
        if (!ok) SDL_strlcpy(game.problem, SDL_GetError(), sizeof game.problem);
    }
    replay_log_free(&replay.log);
    game.theater = theater;
    game.mission = mission;
    return ok;
}

/* The flight that has just ended. PLANNED: with the paths of game.plan_file. */
static void keep_flight(struct replay *replay, const struct loadout *loadout, bool planned)
{
    if (replay->log.steps < REPLAY_SHORTEST) return;
    replay->mission = game.mission;
    SDL_strlcpy(replay->theater, game.theater ? game.theater : "", sizeof replay->theater);
    mission_title(game.mission, replay->title, sizeof replay->title);
    replay->has_loadout = loadout != NULL;
    if (loadout) replay->loadout = *loadout;
    if (!replay_save(replay, planned ? game.plan_file : NULL))
        fprintf(stderr, "The flight was not recorded: %s\n", SDL_GetError());
}

/* Go from screen to screen until the player quits. */
static bool play(struct flight_options *flight, bool start)
{
    struct start_choice choice = {0};
    struct loadout loadout;
    const bool has_start = game.data && game.importer;
    bool search = true, ok = true;
    enum app_request next = start ? APP_START : game.plan ? APP_PLAN : APP_GO_ON;
    const char *directory = NULL;
    static struct replay recorded;
    bool planned = false;
    app.menu.can_plan = game.data != NULL;
    while (next != APP_QUIT) {
        app.request = APP_GO_ON;
        app.menu.can_start = has_start && next != APP_START;
        if (next == APP_START) {
            if (!has_start) break;
            struct start_options o = {game.data, game.game_dir, flight->ui_dir, game.importer,
                                      game.find, search, game.problem};
            app.menu.can_plan = false;
            if (game.mission) {     /* go on where the player has been */
                choice.theater = game.theater;
                choice.mission = game.theater ? game.mission - TRAINING : game.mission;
            }
            choice.replay = game.replay;
            game.replay = NULL;
            int chosen = start_menu_run(&o, &choice);
            app.menu.can_plan = game.data != NULL;
            search = false;
            game.problem[0] = 0;
            if (!chosen) break;
            directory = NULL;
            if (choice.replay) {    /* the list changes */
                SDL_strlcpy(game.replay_file, choice.replay, sizeof game.replay_file);
                game.replay = game.replay_file;
            } else {
                game.theater = choice.theater;
                game.mission = choice.mission + (choice.theater ? TRAINING : 0);
            }
            next = choice.plan ? APP_PLAN : APP_GO_ON;
        }
        if (game.replay) {
            app.menu.can_start = has_start;
            ok = show_replay(flight);
            if (!ok) {
                fprintf(stderr, "%s\n", game.problem);
                if (!has_start || flight->max_frames) return false;
                app.request = APP_START;
                ok = true;
            }
            next = app.request != APP_GO_ON ? app.request : has_start ? APP_START : APP_QUIT;
            continue;
        }
        if (next == APP_PLAN) {
            /* The arenas have no flight paths: open the map with a mission. */
            if (!game.theater && arena_of(game.mission - 1) >= 0) game.mission = 0;
            const char *base = prepare_game();
            app.request = APP_GO_ON;
            app.menu.can_plan = false;
            app.menu.can_start = has_start;
            directory = base ? plan_game(base) : NULL;
            planned = directory != NULL;
            app.menu.can_plan = true;
            if (app.request != APP_GO_ON) {
                next = app.request;
                continue;
            }
        } else if (next == APP_GO_ON) {
            directory = prepare_game();
            planned = false;
        }
        if (!directory && !game.problem[0]) {   /* the map was left */
            next = has_start ? APP_START : APP_QUIT;
            continue;
        }
        ok = false;
        if (directory) {
            int flown;
            struct flight_summary summary = {0};
            flight->game_dir = directory;
            flight->mission = game.mission;
            flight->loadout = loadout_get(game.game_dir, game.theater, game.mission, &loadout)
                                  ? &loadout : NULL;
            /* Tests have no --data; their flights are nobody's. */
            flight->record = game.data && !flight->max_frames ? &recorded.log : NULL;
            flight->summary = !flight->max_frames ? &summary : NULL;
            app.request = APP_GO_ON;
            app.menu.can_start = has_start;
            app.menu.can_plan = game.data && (game.theater || arena_of(game.mission - 1) < 0);
            ok = flight_run(flight, &flown);
            app.menu.can_plan = game.data != NULL;
            if (!ok) SDL_strlcpy(game.problem, SDL_GetError(), sizeof game.problem);
            game.mission = flown;
            if (flight->record) keep_flight(&recorded, flight->loadout, planned);
            replay_log_free(&recorded.log);
            if (ok && summary.ended_by_user) {
                char title[64];
                mission_title(game.mission, title, sizeof title);
                uint32_t scenario = mission_goals_scenario(
                    game.theater, game.theater ? game.mission - TRAINING : game.mission);
                app.request = APP_GO_ON;
                enum debrief_action action = debrief_run(app.renderer, title, game.theater,
                                                         scenario, &summary);
                if (action == DEBRIEF_QUIT) {
                    app.request = APP_QUIT;
                } else if (action == DEBRIEF_RETRY) {
                    app.request = APP_RESTART;
                } else if (app.request == APP_GO_ON) {
                    app.request = has_start ? APP_START : APP_QUIT;
                }
            }
        }
        if (!ok) {
            fprintf(stderr, "%s\n", game.problem);
            if (!has_start || flight->max_frames) return false;
            app.request = APP_START;
            ok = true;
        }
        /* End Mission leads back to the start as well. */
        next = app.request != APP_GO_ON ? app.request : has_start ? APP_START : APP_QUIT;
    }
    return ok;
}

/* Test aid: run one native screen without the game (--ui-demo SCREEN, with
 * --mission as its argument). */
static int ui_demo(int screen, const char *ui_dir)
{
    int value = 0, sel[UI_STATIONS], fuel = 0, accepted = 0, rc;
    SDL_SetRenderLogicalPresentation(app.renderer, 640, 480, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    if (screen == UI_SCREEN_WEAPONS) {
        ui_weapons_default(game.game_dir, game.mission, sel, &fuel);
        rc = ui_weapons_screen(app.renderer, ui_dir, game.game_dir, game.mission, sel, &fuel,
                               &accepted);
    } else {
        return 2;
    }
    printf("screen %d rc=%d value=%d accepted=%d\n", screen, rc, value, accepted);
    return rc == 1 ? 0 : 1;
}

int main(int argc, char **argv)
{
    static const char *const mirrors[] = {"2d", "left", "right", "both"};
    struct flight_options flight = {.runner = getenv("A10_PE32_NATIVE_BIN"), .title = mission_title,
                                    .briefing = mission_briefing,
                                    .eyes = 1, .eye_offset = A10_EYE_OFFSET};
    struct app_options options = {0};
    const char *screen = "auto", *mirror = NULL;
    enum headset headset = HEADSET_OFF;
    int demo = 0, scale = 0;
    bool stereo = false;
    unsigned width = 0, height = 0;

    if (argc == 2 && !strcmp(argv[1], "--openvr-wear")) return vr_wear_report();
    if (!flight.runner) flight.runner = "./build/a10-pe32-native";
    flight.ui_dir = getenv("A10_CUBA_UI_DIR");
    game.game_dir = getenv("A10_CUBA_DATA_DIR");
    user_dirs_init("a10cuba");
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        bool used = true;       /* the value */
        if (!strcmp(a, "--help") || !strcmp(a, "-h")) return usage(argv[0], 0);
        if (!strcmp(a, "--show-paths")) {
            user_dirs_show(stdout);
            return 0;
        }
        if (v && !strcmp(a, "--runner")) flight.runner = v;
        else if (v && !strcmp(a, "--game-dir")) game.game_dir = v;
        else if (v && !strcmp(a, "--data")) game.data = v;
        else if (v && !strcmp(a, "--importer")) game.importer = v;
        else if (v && !strcmp(a, "--find")) {
            if (game.folders < (int)SDL_arraysize(game.find) - 1) game.find[game.folders++] = v;
        }
        else if (v && !strcmp(a, "--theater")) game.theater = v;
        else if (v && !strcmp(a, "--replay")) game.replay = v;
        else if (v && !strcmp(a, "--max-frames")) flight.max_frames = atoi(v);
        else if (v && !strcmp(a, "--snapshot")) flight.snapshot = v;
        else if (v && !strcmp(a, "--scale")) scale = SDL_max(1, atoi(v));
        else if (v && !strcmp(a, "--vr-sim") && headset == HEADSET_OFF) {
            app.simulation = v;
            headset = HEADSET_ON;
        }
        else if (v && !strcmp(a, "--vr-mirror")) mirror = v;
        else if (v && !strcmp(a, "--eye-offset")) {
            stereo = true;
            if (!a10_parse_eye_offset(v, &flight.eye_offset)) {
                fprintf(stderr, "--eye-offset must be an integer from -128 to 128\n");
                return 2;
            }
        }
        else if (v && !strcmp(a, "--mission")) game.mission = atoi(v);
        else if (v && !strcmp(a, "--ui-snapshot")) ui_snapshot_path = v;
        else if (v && !strcmp(a, "--ui-demo")) demo = atoi(v);
        else if (v && !strcmp(a, "--ui-dir")) flight.ui_dir = v;
        else if (v && !strcmp(a, "--screen")) screen = v;
        else if (v && !strcmp(a, "--script")) options.script = v;
        else if (v && user_dirs_option(a, v)) {}
        else {
            used = false;
            if (!strcmp(a, "--qemu")) flight.qemu = QEMU_ALWAYS;
            else if (!strcmp(a, "--no-qemu")) flight.qemu = QEMU_NEVER;
            else if (!strcmp(a, "--vr") && !app.simulation) headset = HEADSET_ON;
            else if (!strcmp(a, "--vr-auto") && !app.simulation) headset = HEADSET_AUTO;
            else if (!strcmp(a, "--opengl")) options.opengl = true;
            else if (!strcmp(a, "--original")) options.original = true;
            else if (!strcmp(a, "--new-renderer")) options.scene = options.opengl = true;
            else if (!strcmp(a, "--cockpit-3d")) options.cockpit = true;
            else if (!strcmp(a, "--cockpit-2d")) options.flat_cockpit = true;
            else if (!strcmp(a, "--shadows")) options.shadows = true;
            else if (!strcmp(a, "--flat-shadows")) options.flat_shadows = true;
            else if (!strcmp(a, "--stereo")) stereo = true;
            else if (!strcmp(a, "--fullscreen")) options.fullscreen = true;
            else if (!strcmp(a, "--plan")) game.plan = true;
            else if (!strcmp(a, "--plan-new")) game.plan = game.plan_new = true;
            else {
                fprintf(stderr, "Unknown option or missing value: %s\n", a);
                return usage(argv[0], 2);
            }
        }
        i += used;
    }
    if ((options.opengl || headset != HEADSET_OFF) && stereo) {
        fprintf(stderr, "--stereo and --eye-offset work without OpenGL and headset only.\n");
        return 2;
    }
    if (options.opengl && options.original) {
        fprintf(stderr, "Choose either OpenGL or --original.\n");
        return 2;
    }
    int view = app.simulation ? VR_MIRROR_BOTH : -1;
    if (mirror) {
        for (view = 0; view < (int)SDL_arraysize(mirrors) && strcmp(mirrors[view], mirror);) ++view;
        if (view == (int)SDL_arraysize(mirrors)) {
            fprintf(stderr, "--vr-mirror expects left, right, both, or 2d.\n");
            return 2;
        }
    }
    if (strcmp(screen, "auto") &&
        (!a10_screen_parse(screen, &width, &height) || width < 640 || height < 480)) {
        fprintf(stderr, "--screen must be auto or WxH, at least 640x480\n");
        return 2;
    }
    if (game.mission < 0) return usage(argv[0], 2);
    if ((game.theater || game.plan) && !game.data) {
        fprintf(stderr, "--theater and --plan need --data.\n");
        return 2;
    }
    if (game.theater) {
        int count = count_missions();
        if (!count) {
            fprintf(stderr, "%s has no missions of %s.\n", game.data, game.theater);
            return 1;
        }
        if (!game.mission) game.mission = 1;
        if (game.mission > count) {
            fprintf(stderr, "This theater has missions 1 to %d.\n", count);
            return 2;
        }
        game.mission += TRAINING;
    }
    if (!demo && !game.theater && game.mission > ARENA_FIRST + ARENA_COUNT) {
        fprintf(stderr, "There are missions 1 to %d.\n", ARENA_FIRST + ARENA_COUNT);
        return 2;
    }
    if (game.plan && game.mission && game.mission > TRAINING + CAMPAIGN) {
        fprintf(stderr, "Only list entries 1 to 16 can be planned.\n");
        return 2;
    }

    if (!game.game_dir) game.game_dir = "./data/disc/A-10Cuba";
    /* The importer unpacks the bitmaps later if a game is added. */
    if (!flight.ui_dir && game.data) {
        snprintf(game.ui_dir, sizeof game.ui_dir, "%s/ui", game.data);
        flight.ui_dir = game.ui_dir;
    }
    game.bitmaps = flight.ui_dir;
    options.no_vr = stereo;
    if (stereo) {
        flight.eyes = 2;
        options.original = true;
    }
    if (width || scale || stereo || demo) {
        if (!scale) scale = stereo ? 1 : 2;
        options.width = width ? (int)width : flight.eyes * 640 * scale;
        options.height = height ? (int)height : 480 * scale;
    }
    options.fallback_width = 1280;
    options.fallback_height = 960;
    if (flight.max_frames || demo) {
        settings_load(&app.settings, NULL);
    } else {
        /* Without a place for them the settings last until the end. */
        const char *dir = user_dir(USER_CONFIG);
        char path[4096];
        bool kept = dir && user_dir_create(dir);
        snprintf(path, sizeof path, "%s/config", dir ? dir : "");
        settings_load(&app.settings, kept ? path : NULL);
    }
    if (view >= 0) settings_override(&app.settings, SET_VR_MIRROR, view);
    if (!app_open(&options)) {
        fprintf(stderr, "%s\n", SDL_GetError());
        return 1;
    }
    int status = 1;
    if (demo && flight.ui_dir) {
        status = ui_demo(demo, flight.ui_dir);
    } else if (headset != HEADSET_OFF && !app_set_headset(headset)) {
        fprintf(stderr, "The headset was asked for and does not work. Not starting.\n");
    } else {
        bool start = game.data && game.importer && !game.mission && !game.plan &&
                     !game.replay;
        if (!start && !game.plan && !game.mission && !game.replay) game.mission = 1;
        if (play(&flight, start) && !app.failed) status = 0;
    }
    app_close();
    return status;
}
