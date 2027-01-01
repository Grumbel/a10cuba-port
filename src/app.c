/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#define _GNU_SOURCE
#include "app.h"
#include "panels.h"
#include "app_hooks.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

struct app app = {.mailbox_fd = -1};

static void draw_panels(void);

/* Around the menu. */
enum { SIDE_PIXELS = MENU_SIDE_WIDTH * MENU_HEIGHT * MENU_SCALE * MENU_SCALE,
       BOTTOM_PIXELS = MENU_WIDTH * PANEL_BOTTOM_HEIGHT * MENU_SCALE * MENU_SCALE };
static uint32_t side_pixels[2][SIDE_PIXELS], bottom_pixels[BOTTOM_PIXELS];
static unsigned panel_revision[PANEL_COUNT];
/* Over the flight: a notice, and help for LB and RB on both sides. */
static uint32_t held_pixels[2][SIDE_PIXELS];
static unsigned held_revision[2];
static bool menu_wanted, told;
static uint32_t notice_pixels[MENU_WIDTH * MENU_HEIGHT * MENU_SCALE * MENU_SCALE];
static unsigned notice_revision;
static unsigned last_revision = 1u << 31;  /* apart from those of the menu */
static Uint64 notice_end;
static int help_layer;          /* shown: 1 LB, 2 RB, 3 both, or 0 */
static char notice[96];         /* first message of the next menu */
static SDL_Keycode swallowed;   /* the key that closed the menu, until it is up */
static int stick_x, stick_y;    /* direction the left stick is held in */
static SDL_Gamepad *pads[8];

/* ---- Scripts: input at certain pictures, for tests -------------------------- */

static struct {
    char *text, *next, *path;
    int wait;
    float x, y;                 /* of the pointer */
    SDL_JoystickID pad;         /* of "plug" */
} script;

static void push_key(const char *name, bool down)
{
    SDL_Event e = {.key = {.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP, .down = down}};
    for (const char *plus; (plus = strchr(name, '+')) && plus[1]; name = plus + 1)
        e.key.mod |= !strncmp(name, "Alt", 3) ? SDL_KMOD_LALT : !strncmp(name, "Ctrl", 4) ? SDL_KMOD_LCTRL
                                                                                         : SDL_KMOD_LSHIFT;
    e.key.key = SDL_GetKeyFromName(name);
    SDL_PushEvent(&e);
}

static void push_motion(float x, float y)
{
    SDL_Event e = {.motion = {.type = SDL_EVENT_MOUSE_MOTION, .x = x, .y = y}};
    e.motion.windowID = SDL_GetWindowID(app.window);
    SDL_PushEvent(&e);
}

/* Press at X, Y and release at X2, Y2. */
static void push_drag(float x, float y, float x2, float y2)
{
    SDL_Event e;
    push_motion(x, y);
    for (int down = 1; down >= 0; --down) {
        if (!down && (x != x2 || y != y2)) push_motion(x = x2, y = y2);
        e = (SDL_Event){.button = {.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP,
                                   .button = SDL_BUTTON_LEFT, .down = down, .clicks = 1, .x = x, .y = y}};
        e.button.windowID = SDL_GetWindowID(app.window);
        SDL_PushEvent(&e);
    }
}

/* One command per line, until the next wait:
 *   wait N        for N pictures
 *   key NAME      press and release, also Alt+M; keydown, keyup
 *   click X Y     in the window
 *   drag X Y X2 Y2
 *   move X Y      the pointer; button down, button up: press there
 *   plug          connect a gamepad that only the script has
 *   pad BUTTON    SDL's name, for example a or start; paddown, padup
 *   drop PATH     a file on the window
 *   move X Y      the mouse
 *   axis NAME V   a stick or trigger of a gamepad, -1 to 1
 *   snapshot FILE the next picture
 *   eyes FILE     the next picture for both eyes, with --vr-sim
 *   print TEXT    to stdout
 *   quit */
static void run_script(void)
{
    if (!script.next || app.busy || (script.wait && --script.wait)) return;
    while (script.next && *script.next && !script.wait && !app.snapshot && !app.eyes && !app.busy) {
        char *line = script.next, *arg;
        script.next = line + strcspn(line, "\n");
        if (*script.next) *script.next++ = 0;
        arg = line + strcspn(line, " ");
        if (*arg) *arg++ = 0;
        float x, y, x2, y2;
        char name[32];
        if (!*line || *line == '#') continue;
        if (!strcmp(line, "wait")) {
            script.wait = SDL_max(1, atoi(arg));
        } else if (!strcmp(line, "key")) {
            push_key(arg, true);
            push_key(arg, false);
            script.wait = 1;
        } else if (!strcmp(line, "keydown") || !strcmp(line, "keyup")) {
            push_key(arg, line[3] == 'd');
        } else if (!strcmp(line, "click") && sscanf(arg, "%f %f", &x, &y) == 2) {
            push_drag(x, y, x, y);
            script.wait = 1;
        } else if (!strcmp(line, "button")) {
            SDL_Event e = {.button = {.type = !strcmp(arg, "down") ? SDL_EVENT_MOUSE_BUTTON_DOWN
                                                                   : SDL_EVENT_MOUSE_BUTTON_UP,
                                      .button = SDL_BUTTON_LEFT, .down = !strcmp(arg, "down"), .clicks = 1,
                                      .x = script.x, .y = script.y,
                                      .windowID = SDL_GetWindowID(app.window)}};
            SDL_PushEvent(&e);
        } else if (!strcmp(line, "drag") && sscanf(arg, "%f %f %f %f", &x, &y, &x2, &y2) == 4) {
            push_drag(x, y, x2, y2);
            script.wait = 1;
        } else if (!strcmp(line, "move") && sscanf(arg, "%f %f", &x, &y) == 2) {
            script.x = x, script.y = y;
            SDL_Event e = {.motion = {.type = SDL_EVENT_MOUSE_MOTION, .x = x, .y = y,
                                        .windowID = SDL_GetWindowID(app.window)}};
            SDL_PushEvent(&e);
        } else if (!strcmp(line, "axis") && sscanf(arg, "%31s %f", name, &x) == 2) {
            SDL_Event e = {.gaxis = {.type = SDL_EVENT_GAMEPAD_AXIS_MOTION, .which = script.pad,
                                     .axis = (Uint8)SDL_GetGamepadAxisFromString(name),
                                     .value = (Sint16)(x * 32767)}};
            SDL_PushEvent(&e);
        } else if (!strcmp(line, "plug")) {
            SDL_VirtualJoystickDesc pad;
            SDL_INIT_INTERFACE(&pad);
            pad.type = SDL_JOYSTICK_TYPE_GAMEPAD;
            pad.naxes = SDL_GAMEPAD_AXIS_COUNT;
            pad.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
            pad.name = "Script";
            script.pad = SDL_AttachVirtualJoystick(&pad);
            if (!script.pad) fprintf(stderr, "plug: %s\n", SDL_GetError());
            script.wait = 2;
        } else if (!strcmp(line, "paddown") || !strcmp(line, "padup")) {
            bool down = line[3] == 'd';
            SDL_Event e = {.gbutton = {.type = down ? SDL_EVENT_GAMEPAD_BUTTON_DOWN
                                                    : SDL_EVENT_GAMEPAD_BUTTON_UP,
                                       .which = script.pad, .down = down,
                                       .button = (Uint8)SDL_GetGamepadButtonFromString(arg)}};
            SDL_PushEvent(&e);
        } else if (!strcmp(line, "pad")) {
            SDL_Event e = {.gbutton = {.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN, .down = true,
                                       .which = script.pad,
                                       .button = (Uint8)SDL_GetGamepadButtonFromString(arg)}};
            SDL_PushEvent(&e);
            e.type = SDL_EVENT_GAMEPAD_BUTTON_UP;
            e.gbutton.down = false;
            SDL_PushEvent(&e);
            script.wait = 1;
        } else if (!strcmp(line, "drop")) {
            SDL_Event e = {.drop = {.type = SDL_EVENT_DROP_FILE, .data = arg}};
            SDL_PushEvent(&e);
            script.wait = 2;
        } else if (!strcmp(line, "snapshot")) {
            app.snapshot = arg;
        } else if (!strcmp(line, "eyes") && app.simulation && app_headset_on()) {
            app.eyes = arg;
        } else if (!strcmp(line, "print")) {
            printf("%s\n", arg);
            fflush(stdout);
        } else if (!strcmp(line, "quit")) {
            SDL_Event e = {.quit = {.type = SDL_EVENT_QUIT}};
            SDL_PushEvent(&e);
            script.next = NULL;
        } else {
            fprintf(stderr, "%s: cannot do \"%s %s\"\n", script.path, line, arg);
            app.failed = true;
            app.request = APP_QUIT;
            script.next = NULL;
        }
    }
}

bool app_has_script(void)
{
    return script.text != NULL;
}

void app_shown(void)
{
    run_script();
}

void app_save_snapshot(void)
{
    if (!app.snapshot) return;
    SDL_RendererLogicalPresentation mode;
    int w, h;
    SDL_GetRenderLogicalPresentation(app.renderer, &w, &h, &mode);
    SDL_SetRenderLogicalPresentation(app.renderer, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
    SDL_Surface *shot = SDL_RenderReadPixels(app.renderer, NULL);
    SDL_SetRenderLogicalPresentation(app.renderer, w, h, mode);
    if (!shot || !SDL_SaveBMP(shot, app.snapshot)) {
        fprintf(stderr, "%s: %s\n", app.snapshot, SDL_GetError());
        app.failed = true;
    }
    SDL_DestroySurface(shot);
    app.snapshot = NULL;
}

/* ---- Window, settings ------------------------------------------------------- */

static void apply_vsync(void)
{
    /* The headset sets the pace while it is on. */
    int interval = app.settings.now[SET_VSYNC] && app.menu.headset == HEADSET_OFF;
    if (app.gl && SDL_GL_MakeCurrent(app.window, gl_view_context(app.gl)))
        SDL_GL_SetSwapInterval(interval);
    SDL_SetRenderVSync(app.renderer, interval);
}

static void apply_setting(enum setting key)
{
    int value = app.settings.now[key];
    switch (key) {
    case SET_FULLSCREEN:
        if (!SDL_SetWindowFullscreen(app.window, value != 0))
            fprintf(stderr, "Full screen: %s\n", SDL_GetError());
        break;
    case SET_VSYNC:
        apply_vsync();
        break;
    case SET_VOLUME:
    case SET_MUTE: {
        /* Loudness is closer to the square of the amplitude. */
        float level = (float)app.settings.now[SET_VOLUME] / 100;
        if (app.audio) SDL_SetAudioStreamGain(app.audio, app.settings.now[SET_MUTE] ? 0 : level * level);
        break;
    }
    case SET_SHADOWS:
        if (app.gl) gl_flight_shadows(app.gl, value != 0);
        break;
    case SET_VR_MIRROR:
        vr_set_mirror((enum vr_mirror)value);
        break;
    case SET_VR_SMOOTH:
        vr_set_smooth(value);
        break;
    case SET_VR_COCKPIT:
        if (app.gl) gl_flight_cockpit(app.gl, value != 0);
        break;
    default:
        break;
    }
}

static void toggle_fullscreen(void)
{
    settings_set(&app.settings, SET_FULLSCREEN, !app.settings.now[SET_FULLSCREEN]);
    apply_setting(SET_FULLSCREEN);
}

static void open_mailbox(void)
{
#ifdef A10_OPENXR
    int fd = memfd_create("a10-vr", MFD_CLOEXEC);
    void *box = MAP_FAILED;
    if (fd >= 0 && ftruncate(fd, sizeof *app.mailbox) == 0)
        box = mmap(NULL, sizeof *app.mailbox, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (box == MAP_FAILED) {
        perror("No headset support: shared memory");
        if (fd >= 0) close(fd);
        return;
    }
    /* The runner gets it as descriptor 6. */
    app.mailbox_fd = fcntl(fd, F_DUPFD_CLOEXEC, 10);
    app.mailbox = box;
    close(fd);
#endif
}

static bool hook_poll(SDL_Event *e);
static void hook_present(SDL_Renderer *renderer);
static void hook_stay(void);
static bool keep_size;

bool app_open(const struct app_options *o)
{
    int *set = app.settings.now;
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO)) return false;
    if (o->fullscreen) settings_override(&app.settings, SET_FULLSCREEN, 1);
    if (o->original) settings_override(&app.settings, SET_POLYGONS, 0);
    if (o->opengl) settings_override(&app.settings, SET_POLYGONS, 1);
    if (o->scene) settings_override(&app.settings, SET_POLYGONS, 2);
    if (o->cockpit) settings_override(&app.settings, SET_COCKPIT, 1);
    if (o->flat_cockpit) settings_override(&app.settings, SET_COCKPIT, 0);
    if (o->shadows) settings_override(&app.settings, SET_SHADOWS, 1);
    if (o->flat_shadows) settings_override(&app.settings, SET_SHADOWS, 0);
    int w = o->width ? o->width : set[SET_WINDOW_WIDTH] ? set[SET_WINDOW_WIDTH] : o->fallback_width;
    int h = o->width ? o->height : set[SET_WINDOW_HEIGHT] ? set[SET_WINDOW_HEIGHT] : o->fallback_height;
    if (set[SET_FULLSCREEN]) flags |= SDL_WINDOW_FULLSCREEN;

    /* Lists and maps use SDL's context. Flight and headset share another,
     * which needs the compatibility profile for the headset. */
    app.window = SDL_CreateWindow("A-10 Cuba!", w, h, flags | SDL_WINDOW_OPENGL);
    app.renderer = app.window ? SDL_CreateRenderer(app.window, "opengl") : NULL;
    app.gl = app.renderer ? gl_flight_open(app.window, true) : NULL;
    apply_setting(SET_SHADOWS);
    if (app.gl) {
        fprintf(stderr, "OpenGL flight: %s\n", gl_view_detail(app.gl));
    } else {
        char reason[256];
        SDL_strlcpy(reason, SDL_GetError(), sizeof reason);
        if (o->opengl) return SDL_SetError("OpenGL flight startup: %s", reason);
        fprintf(stderr, "No OpenGL 3.3, using the game's own picture: %s\n", reason);
        if (app.renderer) SDL_DestroyRenderer(app.renderer);
        if (app.window) SDL_DestroyWindow(app.window);
        app.window = SDL_CreateWindow("A-10 Cuba!", w, h, flags);
        app.renderer = app.window ? SDL_CreateRenderer(app.window, NULL) : NULL;
        if (!app.renderer) return false;
    }
    if (app.gl && !o->no_vr) open_mailbox();

    /* Without a device the game runs silently. */
    SDL_AudioSpec spec = {SDL_AUDIO_S16, 2, 44100};
    app.audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (app.audio) SDL_ResumeAudioStreamDevice(app.audio);
    else fprintf(stderr, "No sound: %s\n", SDL_GetError());

    app.menu.settings = &app.settings;
    app.menu.has_opengl = app.gl != NULL && !o->no_vr;
    app.menu.has_headset = app.mailbox != NULL;
    draw_panels();
    apply_vsync();
    apply_setting(SET_VOLUME);
    if (o->script) {
        script.path = SDL_strdup(o->script);
        script.text = script.next = SDL_LoadFile(o->script, NULL);
        if (!script.text) return false;
    }
    app_hooks.poll = hook_poll;
    app_hooks.present = hook_present;
    app_hooks.stay = hook_stay;
    keep_size = !o->width;
    return true;
}

void app_close(void)
{
    int w, h;
    if (app.window && !(SDL_GetWindowFlags(app.window) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED)) &&
        keep_size && SDL_GetWindowSize(app.window, &w, &h)) {
        settings_set(&app.settings, SET_WINDOW_WIDTH, w);
        settings_set(&app.settings, SET_WINDOW_HEIGHT, h);
    }
    settings_save(&app.settings);
    if (app.menu.headset != HEADSET_OFF) vr_close();
    app.menu.headset = HEADSET_OFF;
    if (app.audio) SDL_DestroyAudioStream(app.audio);
    for (size_t i = 0; i < SDL_arraysize(pads); ++i)
        if (pads[i]) SDL_CloseGamepad(pads[i]);
    if (app.renderer) SDL_DestroyRenderer(app.renderer);
    gl_view_destroy(app.gl);
    if (app.window) SDL_DestroyWindow(app.window);
    if (app.mailbox) munmap(app.mailbox, sizeof *app.mailbox);
    if (app.mailbox_fd >= 0) close(app.mailbox_fd);
    SDL_free(script.text);
    SDL_free(script.path);
    SDL_Quit();
}

void app_flight_size(int *width, int *height)
{
    if (!SDL_GetWindowSizeInPixels(app.window, width, height) || *width <= 0 || *height <= 0) {
        *width = 640;
        *height = 480;
    }
    /* In the headset the instruments are worth the largest art, whatever the
     * window. Only the shape of the window matters for its own picture. */
    if (app_headset_on()) {
        float grow = SDL_max((float)VR_WIDTH / (float)*width, (float)VR_HEIGHT / (float)*height);
        if (grow > 1) {
            *width = (int)SDL_ceilf((float)*width * grow);
            *height = (int)SDL_ceilf((float)*height * grow);
        }
    }
}

/* ---- Headset ---------------------------------------------------------------- */

bool app_headset_on(void)
{
    return app.menu.headset != HEADSET_OFF;
}

bool app_set_headset(enum headset mode)
{
    if (mode == app.menu.headset) return true;
    if (mode != HEADSET_OFF && !app_headset_on()) {
        if (!app.mailbox) return SDL_SetError("There is no OpenXR or no OpenGL 3.3 here");
        if (!vr_open(app.window, app.mailbox, app.simulation, app.gl)) {
            fprintf(stderr, "Headset: %s\n", SDL_GetError());
            return false;
        }
        vr_set_mirror((enum vr_mirror)app.settings.now[SET_VR_MIRROR]);
        apply_setting(SET_VR_COCKPIT);
        apply_setting(SET_VR_SMOOTH);
        /* The window rarely has the focus then. */
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    } else if (mode == HEADSET_OFF) {
        vr_close();
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    }
    app.menu.headset = mode;
    app_hooks.large_text = mode != HEADSET_OFF;
    apply_vsync();
    fprintf(stderr, "Headset %s\n", mode == HEADSET_OFF ? "off" : mode == HEADSET_ON ? "on" : "auto");
    return true;
}

static bool headset_shows(void)
{
    return app_headset_on() && (app.menu.headset == HEADSET_ON || vr_worn());
}

bool app_window_mirrors(void)
{
    return app_headset_on() && app.settings.now[SET_VR_MIRROR] != VR_MIRROR_2D && vr_shown();
}

/* The window shows an eye. The menu lies flat over it, for the mouse. */
static void draw_over_mirror(void)
{
    gl_flight_draw_overlay(app.gl);
    if (app.snapshot && gl_flight_save(app.gl, app.snapshot) != 0) {
        fprintf(stderr, "%s: %s\n", app.snapshot, SDL_GetError());
        app.failed = true;
    }
    app.snapshot = NULL;
}

void app_headset_frame(SDL_Renderer *dialog)
{
    static int worn = -1;
    struct vr_picture picture = {.dialog = dialog, .only_worn = app.menu.headset == HEADSET_AUTO};
    if (!app_headset_on()) return;
    if (!dialog) {
        GlOverlay overlays[APP_OVERLAYS];
        int count = app_overlays(overlays);
        gl_flight_overlay(app.gl, overlays, count);
        picture.before_swap = draw_over_mirror;
    }
    picture.screen = (float)app.settings.now[SET_VR_SCREEN] / 100;
    if (dialog && SDL_CursorVisible()) {
        float x, y, density = SDL_GetWindowPixelDensity(app.window);
        SDL_GetMouseState(&x, &y);
        picture.pointer = 1;
        picture.pointer_x = x * density;
        picture.pointer_y = y * density;
    }
    if (app.menu.depth) {
        picture.menu[VR_MENU] = app.menu.pixels;
        picture.revision[VR_MENU] = app.menu.revision;
        for (int i = 0; i < 2; ++i) {
            picture.menu[VR_MENU_LEFT + i] = side_pixels[i];
            picture.revision[VR_MENU_LEFT + i] = panel_revision[PANEL_LEFT + i];
        }
        picture.menu[VR_MENU_BOTTOM] = bottom_pixels;
        picture.revision[VR_MENU_BOTTOM] = panel_revision[PANEL_BOTTOM];
    } else if (!dialog && (help_layer || SDL_GetTicks() < notice_end)) {
        /* An empty picture without a notice. */
        picture.menu[VR_MENU] = notice_pixels;
        picture.revision[VR_MENU] = notice_revision;
        for (int i = 0; help_layer && i < 2; ++i) {
            picture.menu[VR_MENU_LEFT + i] = held_pixels[i];
            picture.revision[VR_MENU_LEFT + i] = held_revision[i];
        }
    }
    if (app.eyes) {
        SDL_Surface *pair = vr_preview(&picture);
        if (!pair || !SDL_SaveBMP(pair, app.eyes)) {
            fprintf(stderr, "%s: %s\n", app.eyes, SDL_GetError());
            app.failed = true;
        }
        app.eyes = NULL;
    }
    if (!vr_frame(&picture)) {
        /* The game goes on in the window. */
        SDL_strlcpy(notice, SDL_GetError(), sizeof notice);
        fprintf(stderr, "Headset: %s\n", notice);
        app_set_headset(HEADSET_OFF);
        if (app.menu.depth) SDL_strlcpy(app.menu.message, notice, sizeof app.menu.message);
        else menu_wanted = true;
        return;
    }
    if (app.menu.headset == HEADSET_AUTO && vr_worn() != worn) {
        worn = vr_worn();
        fprintf(stderr, "Headset %s\n", worn ? "worn" : "taken off, showing the window");
    }
}

/* ---- Menu ------------------------------------------------------------------- */

/* The menu with its panels needs this much, and looks small in less. */
enum { AROUND_GAP = 6, AROUND_WIDTH = MENU_WIDTH + 2 * (MENU_SIDE_WIDTH + AROUND_GAP),
       AROUND_HEIGHT = MENU_HEIGHT + AROUND_GAP + PANEL_BOTTOM_HEIGHT };

static const float PANEL_SCALE = 1.25f;     /* the smallest that is easy to read */

/* Pixels for a unit of the menu, and whether the panels have room. */
static float menu_scale(int w, int h, bool *panels)
{
    float scale = SDL_min((float)w / AROUND_WIDTH, (float)h / AROUND_HEIGHT);
    *panels = scale >= PANEL_SCALE;
    return *panels ? scale : SDL_min((float)w / MENU_WIDTH, (float)h / MENU_HEIGHT);
}

/* Where the menu is, and whether the panels have room. */
static SDL_FRect menu_place(bool *panels)
{
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(app.window, &w, &h);
    float scale = menu_scale(w, h, panels), high = *panels ? AROUND_HEIGHT : MENU_HEIGHT;
    return (SDL_FRect){((float)w - MENU_WIDTH * scale) / 2, ((float)h - high * scale) / 2,
                       MENU_WIDTH * scale, MENU_HEIGHT * scale};
}

static const struct pad_labels *pad_labels(void)
{
    switch (pads[0] ? SDL_GetGamepadType(pads[0]) : SDL_GAMEPAD_TYPE_STANDARD) {
    case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5:
        return &pad_labels_sony;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        return &pad_labels_nintendo;
    default:
        return &pad_labels_xbox;
    }
}

static void draw_panels(void)
{
    uint32_t *const pixels[] = {side_pixels[0], side_pixels[1], bottom_pixels};
    for (int i = 0; i < PANEL_COUNT; ++i) {
        panel_draw((enum panel)i, pixels[i], pad_labels(), app.menu.gamepad[0]);
        panel_revision[i] = ++last_revision;
    }
}

void app_notice(const char *text)
{
    menu_draw_notice(notice_pixels, text);
    notice_revision = ++last_revision;
    notice_end = SDL_GetTicks() + 2000;
}

void app_pad_help(bool lb, bool rb)
{
    enum { DELAY = 250 };       /* who knows the button does not need it */
    static Uint64 since;
    Uint64 now = SDL_GetTicks();
    int layer = app.settings.now[SET_PAD_HELP] ? lb | rb << 1 : 0;
    if (!layer) since = 0;
    else if (!since) since = now;
    if (layer && now - since < DELAY) layer = 0;
    if (layer == help_layer) return;
    help_layer = layer;
    for (int i = 0; layer && i < 2; ++i) {
        panel_draw_held(i, held_pixels[i], layer & 1, layer & 2, pad_labels());
        held_revision[i] = ++last_revision;
    }
    /* The headset shows both on one plane. */
    if (layer && now >= notice_end) {
        menu_draw_notice(notice_pixels, NULL);
        notice_revision = ++last_revision;
    }
}

static GlOverlay side_overlay(const uint32_t *pixels, unsigned revision, SDL_FRect dest)
{
    return (GlOverlay){pixels, MENU_SIDE_WIDTH * MENU_SCALE, MENU_HEIGHT * MENU_SCALE, revision, dest};
}

int app_overlays(GlOverlay out[APP_OVERLAYS])
{
    int count = 0;
    if (!app.menu.depth) {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(app.window, &w, &h);
        float scale = SDL_min((float)w / MENU_WIDTH, (float)h / MENU_HEIGHT);
        float top = (float)h - MENU_HEIGHT * scale;
        SDL_FRect at = {((float)w - MENU_WIDTH * scale) / 2, top, MENU_WIDTH * scale, MENU_HEIGHT * scale};
        if (SDL_GetTicks() < notice_end)
            out[count++] = (GlOverlay){notice_pixels, MENU_WIDTH * MENU_SCALE, MENU_HEIGHT * MENU_SCALE,
                                       notice_revision, at};
        /* In the upper corners of the window, clear of the instruments, without
         * the empty part. As large as the panels around the menu. */
        bool panels;
        scale = menu_scale(w, h, &panels);
        if (!panels) scale = SDL_min(scale, PANEL_SCALE);
        float side = MENU_SIDE_WIDTH * scale;
        for (int i = 0; help_layer && i < 2; ++i) {
            float x = i ? (float)w - HELD_WIDTH * scale : HELD_WIDTH * scale - side;
            out[count++] = side_overlay(held_pixels[i], held_revision[i],
                                        (SDL_FRect){x, 0, side, MENU_HEIGHT * scale});
        }
        return count;
    }
    bool panels;
    SDL_FRect at = menu_place(&panels);
    out[count++] = (GlOverlay){app.menu.pixels, MENU_WIDTH * MENU_SCALE, MENU_HEIGHT * MENU_SCALE,
                               app.menu.revision, at};
    if (!panels) return count;
    float side = at.w * MENU_SIDE_WIDTH / MENU_WIDTH, gap = at.w * AROUND_GAP / MENU_WIDTH;
    for (int i = 0; i < 2; ++i) {
        float x = i ? at.x + at.w + gap : at.x - side - gap;
        out[count++] = side_overlay(side_pixels[i], panel_revision[PANEL_LEFT + i],
                                    (SDL_FRect){x, at.y, side, at.h});
    }
    out[count++] = (GlOverlay){bottom_pixels, MENU_WIDTH * MENU_SCALE, PANEL_BOTTOM_HEIGHT * MENU_SCALE,
                               panel_revision[PANEL_BOTTOM],
                               {at.x, at.y + at.h + gap, at.w, at.w * PANEL_BOTTOM_HEIGHT / MENU_WIDTH}};
    return count;
}

void app_draw_overlays(void)
{
    GlOverlay overlays[APP_OVERLAYS];
    SDL_RendererLogicalPresentation mode;
    int w, h, count = app_overlays(overlays);
    if (!count) return;
    SDL_GetRenderLogicalPresentation(app.renderer, &w, &h, &mode);
    SDL_SetRenderLogicalPresentation(app.renderer, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
    for (int i = 0; i < count; ++i) {
        SDL_Surface *surface = SDL_CreateSurfaceFrom(overlays[i].width, overlays[i].height,
                                                     SDL_PIXELFORMAT_RGBA32, (void *)overlays[i].pixels,
                                                     overlays[i].width * 4);
        SDL_Texture *texture = surface ? SDL_CreateTextureFromSurface(app.renderer, surface) : NULL;
        if (texture) {
            SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
            SDL_RenderTexture(app.renderer, texture, NULL, &overlays[i].dest);
        }
        SDL_DestroyTexture(texture);
        SDL_DestroySurface(surface);
    }
    SDL_SetRenderLogicalPresentation(app.renderer, w, h, mode);
}

/* The left stick as a direction pad for lists. Returns the button or -1. */
static int stick_button(const SDL_Event *e)
{
    if (e->type != SDL_EVENT_GAMEPAD_AXIS_MOTION) return -1;
    bool across = e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX;
    if (!across && e->gaxis.axis != SDL_GAMEPAD_AXIS_LEFTY) return -1;
    int *held = across ? &stick_x : &stick_y;
    int direction = e->gaxis.value > 18000 ? 1 : e->gaxis.value < -18000 ? -1 : 0;
    if (!direction && abs(e->gaxis.value) > 12000) return -1;
    if (direction == *held) return -1;
    *held = direction;
    if (!direction) return -1;
    return across ? direction > 0 ? SDL_GAMEPAD_BUTTON_DPAD_RIGHT : SDL_GAMEPAD_BUTTON_DPAD_LEFT
                  : direction > 0 ? SDL_GAMEPAD_BUTTON_DPAD_DOWN : SDL_GAMEPAD_BUTTON_DPAD_UP;
}

static void name_gamepad(void)
{
    app.menu.gamepad[0] = 0;
    for (size_t i = 0; i < SDL_arraysize(pads); ++i) {
        if (!pads[i]) continue;
        const char *name = SDL_GetGamepadName(pads[i]);
        SDL_strlcpy(app.menu.gamepad, name ? name : "gamepad", sizeof app.menu.gamepad);
        break;
    }
    draw_panels();
}

static void quick_load(void)
{
    for (int i = 0; i < app.menu.state_count; ++i) {
        if (!app.menu.states[i]->quick) continue;
        app.load_state = app.menu.states[i]->process;
        app.request = APP_LOAD;
        return;
    }
    app_notice("No quick save yet (Alt+S)");
}

/* What works everywhere, also in the menu. Returns whether that was all. */
static bool handle_common(const SDL_Event *e)
{
    switch (e->type) {
    case SDL_EVENT_QUIT:
        app.request = APP_QUIT;
        return true;
    case SDL_EVENT_KEY_DOWN:
        if ((e->key.key == SDLK_RETURN || e->key.key == SDLK_KP_ENTER) && (e->key.mod & SDL_KMOD_ALT)) {
            if (!e->key.repeat) toggle_fullscreen();
            swallowed = e->key.key;
            return true;
        }
        if ((e->key.mod & SDL_KMOD_ALT) && (e->key.key == SDLK_S ? app.menu.can_save :
                                            e->key.key == SDLK_L && app.menu.can_load)) {
            if (e->key.repeat) return true;
            if (e->key.key == SDLK_S) app.save_state = SAVE_QUICK;
            else quick_load();
            app.menu.depth = 0;
            swallowed = e->key.key;
            return true;
        }
        if (headset_shows() && e->key.key == SDLK_R && (e->key.mod & SDL_KMOD_CTRL)) {
            if (!e->key.repeat) vr_recenter();
            swallowed = e->key.key;
            return true;
        }
        if (app_headset_on() && e->key.key == SDLK_M && (e->key.mod & SDL_KMOD_CTRL)) {
            if (!e->key.repeat) {
                settings_set(&app.settings, SET_VR_MIRROR, (app.settings.now[SET_VR_MIRROR] + 1) % 4);
                apply_setting(SET_VR_MIRROR);
            }
            swallowed = e->key.key;
            return true;
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (e->gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_STICK && headset_shows() &&
            !(pads[0] && (SDL_GetGamepadButton(pads[0], SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) ||
                          SDL_GetGamepadButton(pads[0], SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER))))
            vr_recenter();
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
        for (size_t i = 0; i < SDL_arraysize(pads); ++i) {
            if (pads[i]) continue;
            pads[i] = SDL_OpenGamepad(e->gdevice.which);
            break;
        }
        name_gamepad();
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        for (size_t i = 0; i < SDL_arraysize(pads); ++i) {
            if (!pads[i] || SDL_GetGamepadID(pads[i]) != e->gdevice.which) continue;
            SDL_CloseGamepad(pads[i]);
            pads[i] = NULL;
        }
        name_gamepad();
        break;
    default:
        break;
    }
    return false;
}

static bool opens_menu(const SDL_Event *e)
{
    if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat)
        return e->key.key == SDLK_PAUSE || (e->key.key == SDLK_M && (e->key.mod & SDL_KMOD_ALT));
    return e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN &&
           (e->gbutton.button == SDL_GAMEPAD_BUTTON_START || e->gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE);
}

static void act(enum menu_action action)
{
    static const char *const names[] = {"off", "on", "auto"};
    switch (action) {
    case MENU_CHANGED: apply_setting(app.menu.setting); break;
    case MENU_HEADSET:
        if (app_set_headset(app.menu.wanted))
            snprintf(app.menu.message, sizeof app.menu.message, "VR Headset %s", names[app.menu.wanted]);
        else
            snprintf(app.menu.message, sizeof app.menu.message, "%.90s", SDL_GetError());
        break;
    case MENU_RECENTER: vr_recenter(); break;
    case MENU_MAP: app.open_map = true; break;
    case MENU_COCKPIT: app.to_cockpit = true; break;
    case MENU_SAVE: app.save_state = app.menu.process ? app.menu.process : SAVE_NEW; break;
    case MENU_LOAD:
        app.load_state = app.menu.process;
        app.request = APP_LOAD;
        break;
    case MENU_REMOVE: app.remove_state(app.menu.process); break;
    case MENU_RESTART: app.request = APP_RESTART; break;
    case MENU_PLAN: app.request = APP_PLAN; break;
    case MENU_START: app.request = APP_START; break;
    case MENU_QUIT: app.request = APP_QUIT; break;
    case MENU_NOTHING: break;
    }
}

static void menu_event(const SDL_Event *e)
{
    int button = e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ? e->gbutton.button : stick_button(e);
    if (opens_menu(e)) {        /* the same button closes it */
        app.menu.depth = 0;
        if (e->type == SDL_EVENT_KEY_DOWN) swallowed = e->key.key;
        return;
    }
    switch (button) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: act(menu_key(&app.menu, MENU_UP)); break;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: act(menu_key(&app.menu, MENU_DOWN)); break;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: act(menu_key(&app.menu, MENU_LEFT)); break;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: act(menu_key(&app.menu, MENU_RIGHT)); break;
    case SDL_GAMEPAD_BUTTON_SOUTH: act(menu_key(&app.menu, MENU_SELECT)); break;
    case SDL_GAMEPAD_BUTTON_EAST: act(menu_key(&app.menu, MENU_BACK)); break;
    case SDL_GAMEPAD_BUTTON_WEST: act(menu_key(&app.menu, MENU_DELETE)); break;
    default: break;
    }
    if (e->type == SDL_EVENT_KEY_DOWN) {
        enum menu_key key;
        switch (e->key.key) {
        case SDLK_UP: key = MENU_UP; break;
        case SDLK_DOWN: key = MENU_DOWN; break;
        case SDLK_LEFT: key = MENU_LEFT; break;
        case SDLK_RIGHT: key = MENU_RIGHT; break;
        case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: key = MENU_SELECT; break;
        case SDLK_ESCAPE: case SDLK_BACKSPACE: key = MENU_BACK; break;
        case SDLK_DELETE: key = MENU_DELETE; break;
        default: return;
        }
        if (e->key.repeat && key >= MENU_SELECT) return;
        act(menu_key(&app.menu, key));
        if (!app.menu.depth) swallowed = e->key.key;
    }
    if (e->type == SDL_EVENT_MOUSE_WHEEL)
        act(menu_key(&app.menu, e->wheel.y > 0 ? MENU_UP : MENU_DOWN));
    if (e->type == SDL_EVENT_MOUSE_MOTION || e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        bool click = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
        float density = SDL_GetWindowPixelDensity(app.window);
        float x = (click ? e->button.x : e->motion.x) * density;
        float y = (click ? e->button.y : e->motion.y) * density;
        bool panels;
        SDL_FRect at = menu_place(&panels);
        bool hit = menu_point(&app.menu, (int)((x - at.x) * MENU_WIDTH / at.w),
                              (int)((y - at.y) * MENU_HEIGHT / at.h));
        if (click && e->button.button == SDL_BUTTON_RIGHT) act(menu_key(&app.menu, MENU_BACK));
        else if (click && hit) act(menu_key(&app.menu, MENU_SELECT));
    }
}

/* The picture of a screen, over the whole window. */
static void draw_still(SDL_Texture *still)
{
    SDL_RendererLogicalPresentation mode;
    int w, h;
    SDL_GetRenderLogicalPresentation(app.renderer, &w, &h, &mode);
    SDL_SetRenderLogicalPresentation(app.renderer, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
    SDL_RenderTexture(app.renderer, still, NULL, NULL);
    SDL_SetRenderLogicalPresentation(app.renderer, w, h, mode);
}

void app_want_menu(void)
{
    menu_wanted = true;
}

void app_run_menu(void)
{
    SDL_Texture *still = NULL;
    bool pointer = SDL_CursorVisible();
    if (!menu_wanted || app.request != APP_GO_ON) return;
    menu_wanted = false;
    if (!app.redraw) {
        /* The screen has just drawn its picture. */
        SDL_RendererLogicalPresentation mode;
        int w, h;
        SDL_GetRenderLogicalPresentation(app.renderer, &w, &h, &mode);
        SDL_SetRenderLogicalPresentation(app.renderer, 0, 0, SDL_LOGICAL_PRESENTATION_DISABLED);
        SDL_Surface *surface = SDL_RenderReadPixels(app.renderer, NULL);
        SDL_SetRenderLogicalPresentation(app.renderer, w, h, mode);
        still = surface ? SDL_CreateTextureFromSurface(app.renderer, surface) : NULL;
        SDL_DestroySurface(surface);
    }
    if (app.menu_opened) app.menu_opened(true);
    if (app.audio) SDL_PauseAudioStreamDevice(app.audio);
    if (app.audio) SDL_ClearAudioStream(app.audio);
    menu_open(&app.menu);
    SDL_strlcpy(app.menu.message, notice, sizeof app.menu.message);
    notice[0] = 0;
    if (!pointer) SDL_ShowCursor();
    while (app.menu.depth && app.request == APP_GO_ON) {
        SDL_Event e;
        while (app.menu.depth && app.request == APP_GO_ON && SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_KEY_UP && e.key.key == swallowed) swallowed = 0;
            if (!handle_common(&e)) menu_event(&e);
        }
        menu_draw(&app.menu);
        if (app.redraw) {
            app.redraw();
        } else {
            draw_still(still);
            app_headset_frame(app.renderer);
            app_draw_overlays();
            app_save_snapshot();
            SDL_RenderPresent(app.renderer);
        }
        if (!vr_shown()) SDL_Delay(10);
        app_shown();
    }
    app.menu.depth = 0;
    SDL_DestroyTexture(still);
    settings_save(&app.settings);
    if (!pointer) SDL_HideCursor();
    if (app.audio) SDL_ResumeAudioStreamDevice(app.audio);
    if (app.menu_opened) app.menu_opened(false);
}

/* ---- Hooks of the screens --------------------------------------------------- */

static bool hook_poll(SDL_Event *e)
{
    while (app.request == APP_GO_ON && SDL_PollEvent(e)) {
        if ((e->type == SDL_EVENT_KEY_UP || (e->type == SDL_EVENT_KEY_DOWN && e->key.repeat)) &&
            swallowed && e->key.key == swallowed) {
            if (e->type == SDL_EVENT_KEY_UP) swallowed = 0;
            continue;
        }
        if (handle_common(e)) continue;
        if (opens_menu(e)) {
            menu_wanted = true;
            if (e->type == SDL_EVENT_KEY_DOWN) swallowed = e->key.key;
            continue;
        }
        if (!app_hooks.free_stick) {
            int button = stick_button(e);
            if (button >= 0) {
                SDL_JoystickID which = e->gaxis.which;
                *e = (SDL_Event){.gbutton = {.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN, .which = which,
                                             .button = (Uint8)button, .down = true}};
            }
        }
        told = false;
        return true;
    }
    if (app.request == APP_GO_ON) {
        told = false;
        return false;
    }
    if (told) return false;
    told = true;
    *e = (SDL_Event){.quit = {.type = SDL_EVENT_QUIT}};
    return true;
}

static void hook_stay(void)
{
    app.request = APP_GO_ON;
}

static void hook_present(SDL_Renderer *renderer)
{
    if (menu_wanted && app.request == APP_GO_ON) {
        app_run_menu();
        return;
    }
    app_headset_frame(renderer);
    app_save_snapshot();
    SDL_RenderPresent(renderer);
    if (!vr_shown()) SDL_Delay(10);
    app_shown();
}
