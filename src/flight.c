/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* Runs the original game in the i386 runner (through qemu-i386 if the kernel
 * cannot run it), shows the 8-bit frames or polygons it writes to a pipe
 * and sends keyboard, mouse and gamepad state back on a second pipe. */

#define _GNU_SOURCE
#include "flight.h"

#include "arenas.h"
#include "app.h"
#include "app_hooks.h"
#include "pad_keys.h"
#include "status_notice.h"
#include "host_input.h"
#include "live_frame.h"
#include "panel_frame.h"
#include "replay_log.h"
#include "scene_frame.h"
#include "planner.h"
#include "screen_tiers.h"
#include "ui_layout.h"
#include "ui_screens.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { MAX_FRAME = 4096 };

static int read_full(int fd, void *buffer, size_t size)
{
    unsigned char *p = buffer;
    while (size) {
        ssize_t n = read(fd, p, size);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return 0;
        }
        p += n;
        size -= (size_t)n;
    }
    return 1;
}

/* Translate an SDL keycode to a Windows virtual-key code (0 if unmapped). */
static unsigned virtual_key(SDL_Keycode key)
{
    if (key >= 'a' && key <= 'z') return (unsigned)(key - 'a' + 'A');
    if (key >= '0' && key <= '9') return (unsigned)key;
    if (key >= SDLK_F1 && key <= SDLK_F12) return 0x70u + (unsigned)(key - SDLK_F1);
    switch (key) {
    case SDLK_BACKSPACE: return 0x08;  case SDLK_TAB: return 0x09;
    case SDLK_RETURN: return 0x0d;     case SDLK_ESCAPE: return 0x1b;
    case SDLK_SPACE: return 0x20;      case SDLK_PAGEUP: return 0x21;
    case SDLK_PAGEDOWN: return 0x22;   case SDLK_END: return 0x23;
    case SDLK_HOME: return 0x24;       case SDLK_LEFT: return 0x25;
    case SDLK_UP: return 0x26;         case SDLK_RIGHT: return 0x27;
    case SDLK_DOWN: return 0x28;       case SDLK_INSERT: return 0x2d;
    case SDLK_DELETE: return 0x2e;     case SDLK_LSHIFT: case SDLK_RSHIFT: return 0x10;
    case SDLK_LCTRL: case SDLK_RCTRL: return 0x11;
    case SDLK_LALT: case SDLK_RALT: return 0x12;
    case SDLK_CAPSLOCK: return 0x14;
    case SDLK_NUMLOCKCLEAR: return 0x90;
    case SDLK_SCROLLLOCK: return 0x91;
    case SDLK_MINUS: return 0xbd;      case SDLK_EQUALS: return 0xbb;
    case SDLK_COMMA: return 0xbc;      case SDLK_PERIOD: return 0xbe;
    case SDLK_SLASH: return 0xbf;      case SDLK_SEMICOLON: return 0xba;
    case SDLK_LEFTBRACKET: return 0xdb; case SDLK_RIGHTBRACKET: return 0xdd;
    case SDLK_BACKSLASH: return 0xdc;  case SDLK_APOSTROPHE: return 0xde;
    case SDLK_GRAVE: return 0xc0;
    case SDLK_KP_0: return 0x60;       case SDLK_KP_1: return 0x61;
    case SDLK_KP_2: return 0x62;       case SDLK_KP_3: return 0x63;
    case SDLK_KP_4: return 0x64;       case SDLK_KP_5: return 0x65;
    case SDLK_KP_6: return 0x66;       case SDLK_KP_7: return 0x67;
    case SDLK_KP_8: return 0x68;       case SDLK_KP_9: return 0x69;
    case SDLK_KP_PLUS: return 0x6b;    case SDLK_KP_MINUS: return 0x6d;
    default: return 0;
    }
}

/* Cursor selected by the guest's SetCursor. Applied once a window exists. */
static int cursor_mode; /* 0 untouched, 1 hidden, 2 system, 3 colour */
static uint32_t cursor_sys, cursor_w, cursor_h, cursor_hx, cursor_hy;
static uint32_t *cursor_px;
static SDL_Cursor *cursor_live;

static int sdl_system_cursor(uint32_t id)
{
    switch (id) {
    case 32512: return SDL_SYSTEM_CURSOR_DEFAULT;     /* IDC_ARROW */
    case 32513: return SDL_SYSTEM_CURSOR_TEXT;        /* IDC_IBEAM */
    case 32514: return SDL_SYSTEM_CURSOR_WAIT;        /* IDC_WAIT */
    case 32515: return SDL_SYSTEM_CURSOR_CROSSHAIR;   /* IDC_CROSS */
    case 32642: return SDL_SYSTEM_CURSOR_NWSE_RESIZE; /* IDC_SIZENWSE */
    case 32643: return SDL_SYSTEM_CURSOR_NESW_RESIZE;
    case 32644: return SDL_SYSTEM_CURSOR_EW_RESIZE;
    case 32645: return SDL_SYSTEM_CURSOR_NS_RESIZE;
    case 32640: case 32646: return SDL_SYSTEM_CURSOR_MOVE; /* SIZE, SIZEALL */
    case 32648: return SDL_SYSTEM_CURSOR_NOT_ALLOWED; /* IDC_NO */
    case 32649: return SDL_SYSTEM_CURSOR_POINTER;     /* IDC_HAND */
    case 32650: return SDL_SYSTEM_CURSOR_PROGRESS;    /* IDC_APPSTARTING */
    default: return SDL_SYSTEM_CURSOR_DEFAULT;
    }
}

static void apply_host_cursor(SDL_Window *window)
{
    SDL_Cursor *next = NULL, *previous;
    if (!window || !cursor_mode) {
        return;
    }
    if (cursor_mode == 1) {
        SDL_HideCursor();
        return;
    }
    if (cursor_mode == 2) {
        next = SDL_CreateSystemCursor(sdl_system_cursor(cursor_sys));
    } else if (cursor_px && cursor_w && cursor_h) {
        SDL_Surface *surface = SDL_CreateSurfaceFrom(
            (int)cursor_w, (int)cursor_h, SDL_PIXELFORMAT_ARGB8888,
            cursor_px, (int)cursor_w * 4);
        if (surface) {
            next = SDL_CreateColorCursor(surface, (int)cursor_hx, (int)cursor_hy);
            SDL_DestroySurface(surface);
        }
    }
    if (!next) {
        fprintf(stderr, "cursor: %s\n", SDL_GetError());
        return;
    }
    previous = cursor_live;
    SDL_SetCursor(next);
    SDL_ShowCursor();
    if (previous) {
        SDL_DestroyCursor(previous);
    }
    cursor_live = next;
}

/* {0xa10f0003, kind, a} then, for kind 2, height/hotspot and ARGB pixels.
 * Returns 0 when the pipe ends mid-message. */
static int read_cursor_message(int fd, const uint32_t header[3])
{
    uint32_t extra[3];
    if (header[1] == 0) {
        cursor_mode = 1;
        return 1;
    }
    if (header[1] == 1) {
        cursor_mode = 2;
        cursor_sys = header[2];
        return 1;
    }
    if (header[1] != 2 || header[2] == 0 || header[2] > 64) {
        return 0;
    }
    if (!read_full(fd, extra, sizeof extra) || extra[0] == 0 || extra[0] > 64) {
        return 0;
    }
    {
        size_t count = (size_t)header[2] * extra[0];
        uint32_t *pixels = malloc(count * 4);
        if (!pixels || !read_full(fd, pixels, count * 4)) {
            free(pixels);
            return 0;
        }
        free(cursor_px);
        cursor_px = pixels;
        cursor_w = header[2];
        cursor_h = extra[0];
        cursor_hx = extra[1];
        cursor_hy = extra[2];
        cursor_mode = 3;
    }
    return 1;
}

static void send_record(int fd, uint32_t type, uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t rec[4] = {type, a, b, c};
    while (write(fd, rec, sizeof rec) < 0) {
        if (errno == EINTR) continue;
        /* The runner waits for a reply with the frame pipe idle. Dropping
         * it when the input pipe is full would stall both processes. The map
         * waits for its orders to be done. */
        if (errno != EAGAIN || (type != INPUT_UI_RESULT && type != INPUT_LIVE_DATA &&
                                type != INPUT_LIVE_ORDER)) return;
        struct pollfd out = {fd, POLLOUT, 0};
        if (poll(&out, 1, -1) < 0 && errno != EINTR) return;
    }
}

static void send_input(int fd, uint32_t type, uint32_t a, uint32_t b)
{
    send_record(fd, type, a, b, 0);
}

/* Keep mouse conversion, SDL blits and the GL viewport on the same
 * rectangle. Only crop the alignment padding the runner added at the
 * sides. Letterbox tall windows, extreme widths and frames in transit. */
static void fit_frame(SDL_Renderer *renderer, int width, int height, int eyes)
{
    int w, h;
    SDL_RendererLogicalPresentation mode = SDL_LOGICAL_PRESENTATION_LETTERBOX;
    if (eyes && SDL_GetRenderOutputSize(renderer, &w, &h) && w > 0 && h > 0) {
        int64_t extra = (int64_t)width * h - (int64_t)w * height;
        if (extra >= 0 && extra < (int64_t)8 * eyes * h &&
            a10_cockpit_margin(width / eyes, height))
            mode = SDL_LOGICAL_PRESENTATION_OVERSCAN;
    }
    SDL_SetRenderLogicalPresentation(renderer, width, height, mode);
}

static void send_pointer(SDL_Renderer *renderer, int fd, int eyes, int width, float x, float y)
{
    SDL_RenderCoordinatesFromWindow(renderer, x, y, &x, &y);
    if (eyes == 2 && x >= width / 2) x -= width / 2;
    send_input(fd, INPUT_MOVE, (uint32_t)(x < 0 ? 0 : x), (uint32_t)(y < 0 ? 0 : y));
}

/* The Tactical Map takes the place of the game's own. The arenas have none; the
 * menu can end them. */
static void want_map(void)
{
    if (app.menu.can_map) app.open_map = true;
    else app_want_menu();
}

/* SDL gamepad bridge: sticks become joystick axes, buttons become keys. */
struct pad_state {
    bool off;                            /* a replay has its own input */
    SDL_Gamepad *pad;
    int input_fd;
    struct pad_keys keys;
};

static int pad_button_from_sdl(int button)
{
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return GP_A;
    case SDL_GAMEPAD_BUTTON_EAST: return GP_B;
    case SDL_GAMEPAD_BUTTON_WEST: return GP_X;
    case SDL_GAMEPAD_BUTTON_NORTH: return GP_Y;
    case SDL_GAMEPAD_BUTTON_BACK: return GP_BACK;
    case SDL_GAMEPAD_BUTTON_START: return GP_START;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return GP_LSTICK;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return GP_RSTICK;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return GP_LB;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return GP_RB;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return GP_DUP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return GP_DDOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return GP_DLEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return GP_DRIGHT;
    default: return -1;
    }
}

/* For the joystick of the game. Throttle and looking around are keys. */
static void send_stick(int fd, uint32_t axis, int value)
{
    value = gamepad_stick_curve(value, app.settings.now[SET_PAD_SENSITIVITY]);
    send_input(fd, INPUT_JOY_AXIS, axis, gamepad_axis_value(value));
}

static void pad_axis(struct pad_state *st, int axis, Sint16 value)
{
    switch (axis) {
    case SDL_GAMEPAD_AXIS_LEFTX:
        send_stick(st->input_fd, 0, value); break;
    case SDL_GAMEPAD_AXIS_LEFTY:
        send_stick(st->input_fd, 1, value); break;
    case SDL_GAMEPAD_AXIS_RIGHTX:
        pad_keys_stick(&st->keys, value, st->keys.stick_y); break;
    case SDL_GAMEPAD_AXIS_RIGHTY:
        pad_keys_stick(&st->keys, st->keys.stick_x, value); break;
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: {
        int button = axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? GP_LT : GP_RT;
        bool held = st->keys.held[button] != 0;
        if (value > 16000 ? !held : held && value < 12000)
            pad_keys_press(&st->keys, button, !held);
        break;
    }
    default: break;
    }
}

static void pad_open(struct pad_state *st, SDL_JoystickID id)
{
    if (st->pad) return;
    st->pad = SDL_OpenGamepad(id);
    if (st->pad) send_input(st->input_fd, INPUT_JOY_PRESENT, 1, 0);
    else fprintf(stderr, "SDL_OpenGamepad: %s\n", SDL_GetError());
}

static void pad_close(struct pad_state *st, SDL_JoystickID id)
{
    if (!st->pad || SDL_GetGamepadID(st->pad) != id) return;
    pad_keys_release(&st->keys);
    SDL_CloseGamepad(st->pad);
    st->pad = NULL;
    send_input(st->input_fd, INPUT_JOY_PRESENT, 0, 0);
}

/* Native dialogs run their own event loops. Recheck connections and sample
 * held sticks even if the dialog consumed the add or axis motion event. */
static void pad_refresh(struct pad_state *st)
{
    if (st->off) return;
    if (st->pad && !SDL_GamepadConnected(st->pad)) {
        pad_close(st, SDL_GetGamepadID(st->pad));
    }
    if (!st->pad) {
        int count = 0;
        SDL_JoystickID *ids = SDL_GetGamepads(&count);
        for (int i = 0; ids && i < count && !st->pad; ++i) {
            pad_open(st, ids[i]);
        }
        SDL_free(ids);
    }
    if (st->pad) {
        for (int axis = SDL_GAMEPAD_AXIS_LEFTX; axis <= SDL_GAMEPAD_AXIS_RIGHTY; ++axis) {
            pad_axis(st, axis, SDL_GetGamepadAxis(st->pad, axis));
        }
    }
}

/* ---- One run of the game ---------------------------------------------------- */

enum received { GOT_NOTHING, GOT_FRAME, GOT_SCREEN, GOT_END };

static struct {
    const struct flight_options *o;
    pid_t child;
    int frames_fd, input_fd, audio_fd, wake_fd;
    int saving;                 /* SAVE_NEW, SAVE_QUICK, the process to replace, or 0 */
    int loading;                /* the state that is about to go on */
    bool quick;                 /* saving for the shortcut */
    bool shoot;                 /* the first state needs a picture */
    bool gone;                  /* the game has ended, not its messages */
    pid_t loaded;               /* the copy that says it goes on */
    struct pad_state pad;
    bool held[256];             /* keys and mouse buttons the game sees as down */

    /* The last frame, to show again under the menu. */
    int width, height;
    bool live;
    unsigned char palette[1024];
    uint8_t *pixels, *mask;
    uint32_t *rgba, *words, info[2];
    unsigned revision;          /* of the picture */
    SDL_Texture *texture;
    int count;                  /* frames since the start */

    uint32_t screen[2];         /* native screen the runner waits for */
    int window_w, window_h, polygons;   /* last sent to the runner */
    uint32_t *scene;                    /* the message before the next frame */
    bool scene_new;
    bool bare;                          /* the last frame has no picture */
    int hidden;                         /* sent: the window shows the headset's picture */
    int cockpit;                        /* sent: whether the window has it in 3D */
    struct panel *panel;                /* its instruments, or null */
    bool paused;
    bool map, map_paused;       /* the live map is open; its own pause */
    bool map_new;               /* a frame that the map has not shown */
    SDL_Texture *small;         /* for the map */
    uint32_t *small_rgba;
    uint32_t *report, report_size;
    int report_units;
    bool report_new, has_report;
    Uint64 next_step;
    int mission;                /* list entry, from 1 */

    uint32_t steps;             /* of the simulator, for recordings */
    int speed;                  /* of a replay */
    bool still;                 /* the player has paused it */
    bool ended;                 /* by the player, on the map */
    struct status_notice status;
    bool differs;
} run;

/* Say so if a key does nothing. What it does is in the next STATUS_FRAME. */
static void tell_key(unsigned vk, bool down)
{
    char text[64];
    if (status_notice_key(&run.status, vk, down, text, sizeof text)) app_notice(text);
}

static void send_key(unsigned vk, bool down)
{
    tell_key(vk, down);
    if (vk < 256) run.held[vk] = down;
    send_input(run.input_fd, INPUT_KEY, vk, down);
}

static void release_all(void)
{
    if (run.o->replay) return;
    for (unsigned vk = 0; vk < 256; ++vk) {
        if (!run.held[vk]) continue;
        send_input(run.input_fd, vk <= 4 ? INPUT_BUTTON : INPUT_KEY, vk, 0);
        run.held[vk] = false;
    }
    pad_keys_release(&run.pad.keys);
    app_pad_help(false, false);
}

static void pad_key(unsigned vk, bool down)
{
    tell_key(vk, down);
    send_input(run.input_fd, INPUT_KEY, vk, down);
}

static void pad_rudder(int value)
{
    send_stick(run.input_fd, 3, value);
}

static void pad_setup(struct pad_keys *keys, const struct loadout *loadout)
{
    keys->key = pad_key;
    keys->rudder = pad_rudder;
    keys->open_map = want_map;
    keys->notice = app_notice;
    keys->now = SDL_GetTicks();
    for (int i = 0; loadout && i < PAD_STATIONS; ++i) keys->empty[i] = !loadout->stations[i];
}

/* Tell the runner about the window and the 3D view. Returns whether anything
 * is different. */
static bool sync_options(void)
{
    int cockpit = app.gl && run.o->eyes == 1 && !app_headset_on() &&
                  app.settings.now[SET_POLYGONS] == 2 && app.settings.now[SET_COCKPIT];
    int hidden = app_window_mirrors();
    int w, h, polygons = app.gl && run.o->eyes == 1 ? app.settings.now[SET_POLYGONS] : 0;
    bool changed = false;
    app_flight_size(&w, &h);
    if (w != run.window_w || h != run.window_h) {
        send_input(run.input_fd, INPUT_SCREEN, (unsigned)(w / run.o->eyes), (unsigned)h);
        run.window_w = w;
        run.window_h = h;
        changed = true;
    }
    if (polygons != run.polygons) {
        send_input(run.input_fd, INPUT_OPTION, OPTION_POLYGONS, (uint32_t)polygons);
        run.polygons = polygons;
        changed = true;
    }
    if (hidden != run.hidden) {
        send_input(run.input_fd, INPUT_OPTION, OPTION_HIDDEN, (uint32_t)hidden);
        run.hidden = hidden;
        changed = true;
    }
    if (cockpit != run.cockpit) {
        send_input(run.input_fd, INPUT_OPTION, OPTION_COCKPIT, (uint32_t)cockpit);
        if (app.gl) gl_flight_window_cockpit(app.gl, cockpit);
        run.cockpit = cockpit;
        changed = true;
    }
    return changed;
}

/* A file without a name that holds the log for the runner. */
static int replay_file(const struct replay_log *log)
{
    int made = memfd_create("replay", MFD_CLOEXEC), fd = fcntl(made, F_DUPFD_CLOEXEC, 10);
    const char *p = (const char *)log->words;
    size_t left = log->count * REPLAY_WORDS * sizeof *log->words;
    if (made >= 0) close(made);
    while (fd >= 0 && left) {
        ssize_t n = write(fd, p, left);
        if (n <= 0) {
            close(fd);
            return -1;
        }
        p += n;
        left -= (size_t)n;
    }
    if (fd >= 0) lseek(fd, 0, SEEK_SET);
    return fd;
}

static bool start_runner(void)
{
    const struct flight_options *o = run.o;
    char exe[4096], dll[4096], mission_arg[16], screen_arg[24], offset_arg[16], loadout_arg[64];
    const char *args[36];
    int pipes[4][2], n = 0, replay_fd = -1;
    unsigned w, h;
    /* The game renders at the size that fits; the window scales it up. */
    app_flight_size(&run.window_w, &run.window_h);
    a10_screen_for_window((unsigned)(run.window_w / o->eyes), (unsigned)run.window_h, &w, &h);
    if (o->replay) {            /* the game updates what is in view differently */
        w = o->replay->width;
        h = o->replay->height;
    } else if (o->record) {
        o->record->width = w;
        o->record->height = h;
    }
    snprintf(exe, sizeof exe, "%s/A10Cuba.exe", o->game_dir);
    snprintf(dll, sizeof dll, "%s/A10Sim.dll", o->game_dir);
    snprintf(screen_arg, sizeof screen_arg, "%ux%u", w, h);
    args[n++] = "qemu-i386";
    args[n++] = o->runner;
    args[n++] = exe;
    args[n++] = dll;
    args[n++] = "--run-entry";
    args[n++] = "--auto-accept";
    args[n++] = "--frame-fd";
    args[n++] = "3";
    args[n++] = "--input-fd";
    args[n++] = "4";
    args[n++] = "--sync-gamepad";
    args[n++] = "--audio-fd";
    args[n++] = "5";
    args[n++] = "--state-fd";
    args[n++] = "7";
    snprintf(mission_arg, sizeof mission_arg, "%d", run.mission);
    args[n++] = "--mission";
    args[n++] = mission_arg;
    if (o->loadout) {
        loadout_format(o->loadout, loadout_arg, sizeof loadout_arg);
        args[n++] = "--loadout";
        args[n++] = loadout_arg;
    }
    args[n++] = "--screen";
    args[n++] = screen_arg;
    args[n++] = "--resizable";
    if (o->eyes == 2) {
        snprintf(offset_arg, sizeof offset_arg, "%d", o->eye_offset);
        args[n++] = "--eye-offset";
        args[n++] = offset_arg;
    } else {
        /* Both can be switched while flying. */
        if (app.gl) args[n++] = "--opengl";
        if (app.mailbox) {
            args[n++] = "--vr-fd";
            args[n++] = "6";
        }
    }
    if (o->replay) {
        replay_fd = replay_file(o->replay);
        if (replay_fd < 0) return SDL_SetError("Cannot start the replay: %s", strerror(errno));
        args[n++] = "--replay-fd";
        args[n++] = "8";
    } else if (o->record) {
        args[n++] = "--record";
    }
    args[n] = NULL;

    /* Descriptors 3 to 8 are for the runner. 7 is a socket: a saved
     * copy looks for its number without taking another's. */
    for (int i = 0; i < 4; ++i) {
        if ((i == 3 ? socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pipes[i])
                    : pipe2(pipes[i], O_CLOEXEC | (i == 1 || i == 2 ? O_NONBLOCK : 0))) < 0)
            return SDL_SetError("Cannot start the game: %s", strerror(errno));
        for (int k = 0; k < 2; ++k) {
            int moved = fcntl(pipes[i][k], F_DUPFD_CLOEXEC, 10);
            close(pipes[i][k]);
            pipes[i][k] = moved;
        }
    }
    if (app.mailbox) __atomic_store_n(&app.mailbox->state, VR_IDLE, __ATOMIC_RELEASE);
    vr_forget_scene();
    signal(SIGPIPE, SIG_IGN);
    /* A copy of the game loses its parent when it is loaded. */
    prctl(PR_SET_CHILD_SUBREAPER, 1);
    run.child = fork();
    if (run.child == 0) {
        if (dup2(pipes[0][1], 3) < 0 || dup2(pipes[1][0], 4) < 0 || dup2(pipes[2][1], 5) < 0 ||
            dup2(pipes[3][0], 7) < 0 || (replay_fd >= 0 && dup2(replay_fd, 8) < 0) ||
            (app.mailbox && dup2(app.mailbox_fd, 6) < 0)) _exit(127);
        if (o->qemu != QEMU_ALWAYS) {
            /* Not every kernel for 64 bits runs programs for 32, and other
             * processors do not at all. */
            execv(args[1], (char *const *)args + 1);
            if (errno != ENOEXEC || o->qemu == QEMU_NEVER) {
                perror(args[1]);
                _exit(127);
            }
        }
        execvp(args[0], (char *const *)args);
        fprintf(stderr, "This system cannot run 32-bit programs, and there is no %s: %s\n",
                args[0], strerror(errno));
        _exit(127);
    }
    close(pipes[0][1]);
    close(pipes[1][0]);
    close(pipes[2][1]);
    close(pipes[3][0]);
    if (replay_fd >= 0) close(replay_fd);
    run.wake_fd = pipes[3][1];
    run.frames_fd = pipes[0][0];
    run.input_fd = run.pad.input_fd = pipes[1][1];
    run.audio_fd = pipes[2][0];
    return run.child > 0 || SDL_SetError("Cannot start the game: %s", strerror(errno));
}

static void move_audio(void)
{
    unsigned char pcm[16384];
    ssize_t got;
    while ((got = read(run.audio_fd, pcm, sizeof pcm)) > 0) {
        /* Keep latency bounded if the runner outpaces the device. */
        if (app.audio && !run.paused && run.speed == 1 && SDL_GetAudioStreamQueued(app.audio) < 44100 * 4 / 2)
            SDL_PutAudioStreamData(app.audio, pcm, (int)got);
    }
}

/* ---- The list of saved states, docs/savestates.md ------------------------------ */

static int find_state(int process)
{
    for (int i = 0; i < app.menu.state_count; ++i)
        if (app.menu.states[i]->process == process) return i;
    return -1;
}

static void remove_state(int process)
{
    int i = find_state(process);
    if (i < 0) return;
    /* It is a child of the game, which ignores it, or of this process. */
    kill(process, SIGKILL);
    waitpid(process, NULL, 0);
    if (!i) run.shoot = false;
    free(app.menu.states[i]);
    memmove(app.menu.states + i, app.menu.states + i + 1,
            (size_t)(--app.menu.state_count - i) * sizeof *app.menu.states);
}

/* Average the picture down. Its pixels are bytes in the order RGBA. */
static void picture_of_state(const uint32_t *pixels, int width, int height)
{
    if (!run.shoot || !app.menu.state_count) return;
    struct saved_state *state = app.menu.states[0];
    float scale = SDL_max(1, SDL_max((float)width / STATE_WIDTH, (float)height / STATE_HEIGHT));
    int w = SDL_max(1, (int)((float)width / scale)), h = SDL_max(1, (int)((float)height / scale));
    run.shoot = false;
    for (int y = 0; y < h; ++y) {
        int top = y * height / h, bottom = SDL_max(top + 1, (y + 1) * height / h);
        for (int x = 0; x < w; ++x) {
            int left = x * width / w, right = SDL_max(left + 1, (x + 1) * width / w);
            uint32_t sum[3] = {0}, n = (uint32_t)((right - left) * (bottom - top));
            for (int j = top; j < bottom; ++j)
                for (int i = left; i < right; ++i)
                    for (int c = 0; c < 3; ++c) sum[c] += pixels[j * width + i] >> 8 * c & 0xff;
            state->picture[y * w + x] = 0xff000000u | sum[2] / n << 16 | sum[1] / n << 8 | sum[0] / n;
        }
    }
    state->width = w;
    state->height = h;
}

static void saved_state(int process)
{
    int replaced = run.saving;
    run.saving = 0;
    struct saved_state *state = process ? calloc(1, sizeof *state) : NULL;
    if (!state) {
        if (process) kill(process, SIGKILL);
        app_notice("The state could not be saved");
        return;
    }
    for (int i = 0; replaced == SAVE_QUICK && i < app.menu.state_count; ++i)
        if (app.menu.states[i]->quick) replaced = app.menu.states[i]->process;
    state->quick = run.quick;
    if (replaced > 0) remove_state(replaced);
    state->process = process;
    state->mission = run.mission;
    time_t now = time(NULL);
    strftime(state->when, sizeof state->when, "%Y-%m-%d %H:%M", localtime(&now));
    if (run.o->title) run.o->title(run.mission, state->where, sizeof state->where);
    memmove(app.menu.states + 1, app.menu.states,
            (size_t)app.menu.state_count++ * sizeof *app.menu.states);
    app.menu.states[0] = state;
    run.shoot = true;
    app_notice(state->quick ? "Quick save done" : "State saved");
}

/* The state that goes on has left a new copy, or 0. */
static void loaded_state(int process)
{
    int i = find_state(run.loading);
    if (i < 0) return;
    if (process) app.menu.states[i]->process = process;
    else remove_state(run.loading);
}

static enum received bad(const char *what)
{
    SDL_SetError("The game stopped: %s", what);
    return GOT_END;
}

/* Read a message that is known to have begun. */
/* Whether the window shows the world between the simulator's steps, as the
 * headset does. Recordings have exactly one picture for each step. */
static bool between_steps(void)
{
    return run.live && run.speed == 1 && app.gl && gl_flight_has_scene(app.gl) && !app_headset_on() &&
           !run.o->max_frames && !app_has_script();
}

/* The instruments of the cockpit in 3D (panel_frame.h). */
struct panel {
    int width, height, down, needle_count;
    int shake[2];               /* right and down */
    bool fresh;                 /* it came with the next frame */
    bool glass;
    struct vr_needle needles[VR_NEEDLES];
    short switches[VR_SWITCHES], horizon[VR_HORIZON], controls[VR_CONTROLS];
    struct vr_lamps lamps;
    struct vr_contact contacts[VR_CONTACTS];
    int drums[VR_DRUMS];
    uint32_t words[PANEL_WORD_LIMIT];
};

static bool read_panel(uint32_t count, uint32_t needles)
{
    if (!run.panel) run.panel = calloc(1, sizeof *run.panel);
    struct panel *p = run.panel;
    if (!p || needles > VR_NEEDLES || count != PANEL_HEAD + 3 * needles ||
        !read_full(run.frames_fd, p->words, count * sizeof *p->words)) return false;
    const uint32_t *in = p->words, w = in[PANEL_COLUMNS], h = in[PANEL_ROWS];
    if (!w || w > VR_WIDTH || !h || h > VR_PANEL_HEIGHT) return false;
    p->width = (int)w;
    p->height = (int)h;
    p->down = (int32_t)in[PANEL_DOWN];
    p->shake[0] = (int16_t)in[PANEL_SHAKE];
    p->shake[1] = (int16_t)(in[PANEL_SHAKE] >> 16);
    p->glass = in[PANEL_GLASS] != 0;
    p->needle_count = (int)needles;
    memcpy(p->switches, in + PANEL_SWITCHES, sizeof p->switches);
    memcpy(p->horizon, in + PANEL_HORIZON, sizeof p->horizon);
    memcpy(p->drums, in + PANEL_DRUMS, sizeof p->drums);
    memcpy(p->controls, in + PANEL_CONTROLS, sizeof p->controls);
    memcpy(&p->lamps, in + PANEL_LAMPS, sizeof p->lamps);
    memcpy(p->contacts, in + PANEL_CONTACTS, sizeof p->contacts);
    memcpy(p->needles, in + PANEL_HEAD, needles * sizeof *p->needles);
    p->fresh = true;
    return true;
}

/* With the palette and the view of the frame that has just come. */
static void use_panel(void)
{
    struct panel *p = run.panel;
    uint32_t palette[256];
    memcpy(palette, run.palette, sizeof palette);
    float near_z = (float)(run.words[2] & 0xffff);
    GlPanel to = {.window = true, .still = !between_steps(), .width = p->width, .height = p->height,
                  .top = -(int16_t)(run.words[0] >> 16) / 4 - p->shake[1] + p->down,
                  .shake = {p->shake[0], p->shake[1]},
                  .focal = (int)SDL_lroundf(fabsf((float)(int16_t)run.words[1] * near_z * 0.25f)),
                  .glass = p->glass, .needles = p->needles, .needle_count = p->needle_count,
                  .needle_colour = palette[0xc0], .switches = p->switches,
                  .horizon = p->horizon, .drums = p->drums, .controls = p->controls,
                  .lamps = &p->lamps, .contacts = p->contacts,
                  .contact_colour = {palette[RADAR_CONTACT], palette[RADAR_FIRED]},
                  .sky = palette[0xe0], .ground = palette[0xe4]};
    p->fresh = false;
    if (to.focal > 0) gl_flight_panel(app.gl, &to);
}

/* The log of the flight, or how far a replay is. */
static bool read_log(uint32_t count, bool differs)
{
    static uint32_t words[1024 * REPLAY_WORDS];
    uint32_t head[3];
    struct replay_log *log = run.o->record;
    if (!read_full(run.frames_fd, head, sizeof head)) return false;
    run.steps = head[0];
    if (log) {
        log->steps = head[0];
        log->result = (int32_t)head[2];
        if (!replay_log_put(log, head[1], NULL, 0)) return false;
    }
    while (count) {
        uint32_t part = SDL_min(count, 1024);
        if (!read_full(run.frames_fd, words, part * REPLAY_WORDS * sizeof *words)) return false;
        if (log && !replay_log_put(log, log->count, words, part)) return false;
        count -= part;
    }
    if (differs && !run.differs) {
        fprintf(stderr, "Replay: step %u differs from the flight\n", (unsigned)run.steps);
        app_notice("This replay no longer matches the flight");
    }
    run.differs |= differs;
    return true;
}

static enum received receive(void)
{
    uint32_t header[3];
    if (!read_full(run.frames_fd, header, sizeof header)) {
        SDL_ClearError();
        return GOT_END;
    }
    if (header[0] == 0xa10f0003u) {
        if (!read_cursor_message(run.frames_fd, header)) return bad("bad cursor");
        if (!run.paused && !run.map) apply_host_cursor(app.window);
        return GOT_NOTHING;
    }
    if (header[0] == STATE_MESSAGE) {
        run.loaded = (pid_t)header[1];
        if (header[1]) loaded_state((int)header[2]);
        else saved_state((int)header[2]);
        return GOT_NOTHING;
    }
    if (header[0] == REPLAY_MESSAGE)
        return read_log(header[1], header[2] != 0) ? GOT_NOTHING : bad("bad recording");
    if (header[0] == SCENE_FRAME) {
        if (!app.gl || !header[1] || header[1] > SCENE_WORD_LIMIT) return bad("bad scene");
        if (!run.scene) run.scene = malloc(SCENE_WORD_LIMIT * sizeof *run.scene);
        if (!run.scene || !read_full(run.frames_fd, run.scene, header[1] * sizeof *run.scene))
            return bad("incomplete scene");
        if (gl_flight_scene(app.gl, run.scene, header[1]) != 0) return bad(SDL_GetError());
        run.scene_new = true;
        return GOT_NOTHING;
    }
    if (header[0] == STATUS_FRAME) {
        int32_t words[STATUS_WORDS];
        char text[96];
        if (header[1] != STATUS_WORDS || !read_full(run.frames_fd, words, sizeof words))
            return bad("bad status");
        if (status_notice_take(&run.status, header[2], words, SDL_GetTicks(), text, sizeof text) &&
            !run.o->replay)
            app_notice(text);
        return GOT_NOTHING;
    }
    if (header[0] == PANEL_FRAME) {
        if (!read_panel(header[1], header[2])) return bad("bad instruments");
        return GOT_NOTHING;
    }
    if (header[0] == LIVE_REPORT) {
        if (header[1] < LIVE_HEAD || header[1] > LIVE_WORD_LIMIT || header[2] > LIVE_UNIT_LIMIT ||
            !read_full(run.frames_fd, run.report, header[1] * sizeof *run.report))
            return bad("bad map report");
        run.report_size = header[1];
        run.report_units = (int)header[2];
        run.report_new = true;
        run.has_report = true;
        app.menu.viewing = run.report[LIVE_VIEWED] != 0;
        return GOT_NOTHING;
    }
    if (header[0] == 0xa10f0002u) {
        if (header[1] != UI_SYNC_GAMEPAD) {
            memcpy(run.screen, header + 1, sizeof run.screen);
            return GOT_SCREEN;
        }
        pad_refresh(&run.pad);
        /* The runner may be a new process. It has to hear everything again. */
        run.polygons = run.cockpit = run.window_w = -1;
        app.menu.viewing = false;
        sync_options();
        if (run.o->record) run.o->record->joystick = run.pad.pad != NULL;
        send_input(run.input_fd, INPUT_UI_RESULT, UI_SYNC_GAMEPAD,
                   run.o->replay ? run.o->replay->joystick : run.pad.pad != NULL);
        if (run.o->replay) return GOT_NOTHING;
        if (run.pad.pad) {
            const char *name = SDL_GetGamepadName(run.pad.pad);
            fprintf(stderr, "Flight controls: joystick 0 (%s)\n", name ? name : "SDL gamepad");
        } else {
            fprintf(stderr, "Flight controls: mouse (no SDL gamepad detected)\n");
        }
        return GOT_NOTHING;
    }
    run.bare = header[0] == A10_BARE_FRAME;
    run.live = app.gl && (header[0] == A10_LIVE_FRAME || run.bare);
    if (run.bare && !run.scene_new) return bad("a frame without a picture");
    if (app.gl) gl_flight_use_scene(app.gl, run.scene_new);
    run.scene_new = false;
    if ((!run.live && header[0] != 0xa10f0001u) || !header[1] || !header[2] ||
        header[1] > MAX_FRAME || header[2] > MAX_FRAME) return bad("bad frame header");
    size_t size = (size_t)header[1] * header[2];
    if ((int)header[1] != run.width || (int)header[2] != run.height) {
        run.width = (int)header[1];
        run.height = (int)header[2];
        free(run.pixels);
        free(run.mask);
        free(run.rgba);
        SDL_DestroyTexture(run.texture);
        run.pixels = malloc(size);
        run.mask = malloc(size);
        run.rgba = malloc(size * 4);
        run.texture = SDL_CreateTexture(app.renderer, SDL_PIXELFORMAT_RGBA32,
                                        SDL_TEXTUREACCESS_STREAMING, run.width, run.height);
        if (!run.texture || !run.pixels || !run.mask || !run.rgba) return bad("out of memory");
        SDL_SetTextureScaleMode(run.texture, SDL_SCALEMODE_NEAREST);
    }
    /* Not one of an earlier flight either. */
    static unsigned revision;
    if (!++revision) ++revision;
    run.revision = revision;
    if (!read_full(run.frames_fd, run.palette, sizeof run.palette) ||
        (!run.bare && !read_full(run.frames_fd, run.pixels, size))) return bad("incomplete frame");
    if (run.live) {
        if (!read_full(run.frames_fd, run.info, sizeof run.info) ||
            !run.info[0] || run.info[0] > LIVE_WORDS || run.info[1] > 255 ||
            !read_full(run.frames_fd, run.words, run.info[0] * sizeof *run.words) ||
            (!run.bare && !read_full(run.frames_fd, run.mask, size))) return bad("invalid OpenGL frame");
    }
    if (run.live && run.panel && run.panel->fresh) use_panel();
    app.menu.flying = true;
    /* The map has nothing to show of the network arenas. */
    app.menu.can_map = !run.o->replay && run.mission > 0 && !run.map && arena_of(run.mission - 1) < 0;
    app.menu.can_save = !run.map && !run.o->replay;
    return GOT_FRAME;
}

/* The next message within TIMEOUT milliseconds. */
static enum received receive_within(int timeout)
{
    struct pollfd in = {run.frames_fd, POLLIN, 0};
    int ready = poll(&in, 1, timeout);
    if (ready > 0) return receive();
    /* The saved copy keeps the pipe open when the game ends. */
    if (run.gone) {
        SDL_ClearError();
        return GOT_END;
    }
    run.gone = app.menu.state_count && waitpid(run.child, NULL, WNOHANG) == run.child;
    return ready < 0 && errno != EINTR ? bad(strerror(errno)) : GOT_NOTHING;
}

/* Show the last frame, with the menu if it is open. */
static bool show_frame(void)
{
    SDL_FRect dest;
    if (!run.width) return true;
    fit_frame(app.renderer, run.width, run.height, run.o->eyes);
    if (run.shoot && app.gl) gl_flight_capture(app.gl, picture_of_state);
    if (app_window_mirrors()) return true;      /* vr_frame shows the window */
    if (run.live) {
        GlOverlay overlays[APP_OVERLAYS];
        int count = app_overlays(overlays);
        gl_flight_overlay(app.gl, overlays, count);
        if (!SDL_GetRenderLogicalPresentationRect(app.renderer, &dest)) return false;
        const char *save = app.snapshot;
        app.snapshot = NULL;
        return gl_flight_present(app.gl, &dest, run.width, run.height, run.palette,
                                 run.bare ? NULL : run.pixels, run.bare ? NULL : run.mask,
                                 run.revision, run.info[1], run.words, run.info[0], save) == 0;
    }
    for (size_t i = 0; i < (size_t)run.width * (size_t)run.height; i++) {
        const unsigned char *c = run.palette + run.pixels[i] * 4;
        run.rgba[i] = 0xff000000u | (uint32_t)c[2] << 16 | (uint32_t)c[1] << 8 | c[0];
    }
    if (run.shoot) picture_of_state(run.rgba, run.width, run.height);
    SDL_UpdateTexture(run.texture, NULL, run.rgba, run.width * 4);
    SDL_SetRenderDrawColor(app.renderer, 0, 0, 0, 255);
    SDL_RenderClear(app.renderer);
    SDL_RenderTexture(app.renderer, run.texture, NULL, NULL);
    app_draw_overlays();
    app_save_snapshot();
    return SDL_RenderPresent(app.renderer);
}

static void menu_opened(bool open)
{
    run.paused = open;
    if (open) release_all();
    send_input(run.input_fd, INPUT_OPTION, OPTION_PAUSE, open || run.still);
    if (!open) {
        apply_host_cursor(app.window);
        pad_refresh(&run.pad);
    }
}

/* A picture under the menu. The game draws a single new one if a setting has
 * changed or the headset has none yet for its cockpit. */
static void redraw(void)
{
    enum received got = GOT_NOTHING;
    move_audio();
    while (!run.screen[0] && (got = receive_within(0)) != GOT_END &&
           (got == GOT_FRAME || got == GOT_SCREEN)) {}
    if (got == GOT_END) app.menu.depth = 0;     /* the loop finds out as well */
    bool step = sync_options();
    if (app_headset_on() && !vr_has_scene() && SDL_GetTicks() >= run.next_step) step = true;
    if (step) {
        send_input(run.input_fd, INPUT_OPTION, OPTION_PAUSE, 2);
        run.next_step = SDL_GetTicks() + 250;
    }
    app_headset_frame(NULL);
    show_frame();
}

/* The game wants to show a screen of its own. Returns false to end. */
static bool native_screen(void)
{
    const uint32_t screen = run.screen[0];
    run.screen[0] = 0;
    /* The game is back at its mission list. Another mission needs another
     * runner, and the start screen has the list. */
    if (screen == UI_SCREEN_MISSIONS) return false;
    send_input(run.input_fd, INPUT_UI_RESULT, screen, UI_PAUSE_RESUME);
    if (!run.o->replay) want_map();
    return true;
}

/* ---- Saving and loading ------------------------------------------------------- */

static void save_state(void)
{
    int wanted = app.save_state;
    bool quick = wanted == SAVE_QUICK, full = app.menu.state_count == MENU_STATES;
    app.save_state = 0;
    if (run.saving || !app.menu.can_save) return;
    for (int i = 0; quick && i < app.menu.state_count; ++i) full &= !app.menu.states[i]->quick;
    if (full && wanted <= 0) {
        app_notice("No room: delete a saved state in the menu");
        return;
    }
    /* No key should be down when it is loaded. */
    release_all();
    run.saving = wanted;
    run.quick = quick;
    send_input(run.input_fd, INPUT_OPTION, OPTION_SAVE, 0);
    pad_refresh(&run.pad);
}

/* End the game and let the copy app.load_state go on. */
static bool load_state(void)
{
    unsigned char rest[4096];
    struct pollfd in = {run.frames_fd, POLLIN, 0};
    int found = find_state(app.load_state);
    app.request = APP_GO_ON;
    if (found < 0 || run.saving) return true;
    const struct saved_state *state = app.menu.states[found];
    if (waitpid(state->process, NULL, WNOHANG) == state->process || kill(state->process, 0) != 0) {
        remove_state(state->process);
        app_notice("This state is gone");
        return true;
    }
    release_all();
    if (!run.gone) {
        kill(run.child, SIGKILL);
        waitpid(run.child, NULL, 0);
    }
    /* Nobody writes now; what is left is from the past. */
    while (poll(&in, 1, 0) > 0 && read(run.frames_fd, rest, sizeof rest) > 0) {}
    while (read(run.audio_fd, rest, sizeof rest) > 0) {}
    if (app.audio) SDL_ClearAudioStream(app.audio);
    if (app.mailbox) __atomic_store_n(&app.mailbox->state, VR_IDLE, __ATOMIC_RELEASE);
    vr_forget_scene();
    run.child = run.loading = state->process;
    run.mission = state->mission;
    run.loaded = 0;
    run.status.known = false;
    run.gone = run.paused = false;
    run.screen[0] = 0;
    app.menu.viewing = false;
    uint32_t number = (uint32_t)state->process;
    if (write(run.wake_fd, &number, sizeof number) != sizeof number)
        return SDL_SetError("The saved state is gone.");
    Uint64 end = SDL_GetTicks() + 5000;
    while (!run.loaded) {
        if (receive_within(100) == GOT_END || SDL_GetTicks() > end)
            return SDL_SetError("The saved state cannot be loaded.");
    }
    run.polygons = run.window_w = -1;
    sync_options();
    send_input(run.input_fd, INPUT_JOY_PRESENT, run.pad.pad != NULL, 0);
    pad_refresh(&run.pad);
    apply_host_cursor(app.window);
    app_notice("State loaded");
    return true;
}

/* Whether the player wants to go somewhere else. */
static bool leaving(void)
{
    return app.request != APP_GO_ON && (app.request != APP_LOAD || !load_state());
}

/* ---- The map of the running mission ------------------------------------------- */

static void map_order(enum live_order order, uint32_t unit, uint32_t value,
                      const uint32_t *words, size_t size)
{
    for (size_t i = 0; i < size; i += 3) {
        send_record(run.input_fd, INPUT_LIVE_DATA, words[i], i + 1 < size ? words[i + 1] : 0,
                    i + 2 < size ? words[i + 2] : 0);
    }
    if (order == LIVE_TAKE_OVER) app_notice("A: autopilot on or off");
    send_record(run.input_fd, INPUT_LIVE_ORDER, (uint32_t)order | (uint32_t)size << 8, unit, value);
}

/* Standing still, the game makes one more step for the map's orders. */
static void map_pause(bool on)
{
    run.map_paused = on;
    send_input(run.input_fd, INPUT_OPTION, OPTION_PAUSE, on ? 2 : 0);
}

static void map_menu_opened(bool open)
{
    send_input(run.input_fd, INPUT_OPTION, OPTION_PAUSE, open || run.map_paused);
}

static const uint32_t *map_report(size_t *words, int *units, bool *ended)
{
    struct pollfd in = {run.frames_fd, POLLIN, 0};
    run.report_new = false;
    move_audio();
    /* A few at a time: the simulator can be faster than the window. */
    for (int i = 0; i < 8 && !*ended && poll(&in, 1, 0) > 0; ++i) {
        enum received got = receive();
        *ended = got == GOT_END || got == GOT_SCREEN;
        run.map_new |= got == GOT_FRAME && !run.live;
    }
    *ended |= run.gone || (app.menu.state_count && waitpid(run.child, NULL, WNOHANG) == run.child &&
                           (run.gone = true));
    *words = run.report_size;
    *units = run.report_units;
    return run.report_new ? run.report : NULL;
}

/* The last frame, averaged down to at most twice MAP_PICTURE pixels. */
static SDL_Texture *map_picture(void)
{
    enum { MAP_PICTURE = 480 };
    if (!run.map_new) return run.small;
    int part = SDL_max(1, run.width / MAP_PICTURE), w = run.width / part, h = run.height / part;
    run.map_new = false;
    if (!run.small || run.small->w != w || run.small->h != h) {
        SDL_DestroyTexture(run.small);
        free(run.small_rgba);
        run.small_rgba = malloc((size_t)w * (size_t)h * sizeof *run.small_rgba);
        run.small = SDL_CreateTexture(app.renderer, SDL_PIXELFORMAT_RGBA32,
                                      SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!run.small || !run.small_rgba) return NULL;
        SDL_SetTextureBlendMode(run.small, SDL_BLENDMODE_NONE);
    }
    const unsigned n = (unsigned)(part * part);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            unsigned r = 0, g = 0, b = 0;
            for (int j = 0; j < part; ++j) {
                const uint8_t *from = run.pixels + (y * part + j) * run.width + x * part;
                for (int i = 0; i < part; ++i) {
                    const unsigned char *c = run.palette + from[i] * 4;
                    r += c[0];
                    g += c[1];
                    b += c[2];
                }
            }
            run.small_rgba[y * w + x] = 0xff000000u | b / n << 16 | g / n << 8 | r / n;
        }
    }
    SDL_UpdateTexture(run.small, NULL, run.small_rgba, w * 4);
    return run.small;
}

static void map_finish(bool restart)
{
    if (restart) app.request = APP_RESTART;
    else run.ended = true;
}

static bool show_map(void)
{
    char file[4096], terrain[4096], mission[16];
    const bool training = run.mission <= 4;
    const char *kind = training ? "Training" : "";
    const struct planner_live live = {map_report, map_order, map_pause, map_picture, map_finish,
                                      true};
    snprintf(file, sizeof file, "%s/Missions/Cuba%sModels.db", run.o->game_dir, kind);
    snprintf(terrain, sizeof terrain, "%s/Missions/Cuba%sTerrain.db", run.o->game_dir, kind);
    /* The position in the file: 18 others come before those for training. */
    snprintf(mission, sizeof mission, "%d", training ? 18 + run.mission : run.mission - 4);
    const struct planner_options o = {.file = file, .terrain = terrain, .mission = mission,
                                      .live = &live, .briefing = run.o->briefing,
                                      .briefing_offset = training ? -18 : 4};
    app.open_map = false;
    if (!app.menu.can_map) return true;
    release_all();
    run.map = true;
    app.menu.can_map = app.menu.can_save = false;
    app.menu_opened = map_menu_opened;
    app.redraw = NULL;
    send_input(run.input_fd, INPUT_OPTION, OPTION_MAP, 1);
    /* The map draws with SDL and needs ready pictures. */
    send_input(run.input_fd, INPUT_OPTION, OPTION_POLYGONS, 0);
    run.polygons = -1;
    map_pause(true);
    bool ok = planner_run(app.renderer, &o) >= 0;
    if (!ok) {
        fprintf(stderr, "The map cannot read %s.\n", file);
        app_want_menu();
    }
    send_input(run.input_fd, INPUT_OPTION, OPTION_MAP, 0);
    send_input(run.input_fd, INPUT_OPTION, OPTION_PAUSE, 0);
    run.map = run.map_new = false;
    SDL_DestroyTexture(run.small);
    run.small = NULL;
    app.menu.can_map = true;
    app.menu_opened = menu_opened;
    app.redraw = redraw;
    apply_host_cursor(app.window);
    pad_refresh(&run.pad);
    return ok;
}

/* ---- Replays ------------------------------------------------------------------- */

enum { FASTEST = 8 };

static void replay_notice(void)
{
    char text[80], now[16], end[16];
    replay_time(run.steps, now, sizeof now);
    replay_time(run.o->replay->steps, end, sizeof end);
    if (run.still) snprintf(text, sizeof text, "Paused  %s of %s", now, end);
    else snprintf(text, sizeof text, "%dx  %s of %s", run.speed, now, end);
    app_notice(text);
}

static void replay_speed(int speed)
{
    if (speed < 1 || speed > FASTEST) return;
    run.speed = speed;
    if (speed > 1 && app.audio) SDL_ClearAudioStream(app.audio);
    send_input(run.input_fd, INPUT_OPTION, OPTION_SPEED, (uint32_t)speed);
}

/* Returns false to end it. */
static bool replay_event(const SDL_Event *e)
{
    SDL_Keycode key = e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat ? e->key.key : 0;
    if (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        switch (e->gbutton.button) {
        case SDL_GAMEPAD_BUTTON_SOUTH: key = SDLK_SPACE; break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: key = SDLK_LEFT; break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: key = SDLK_RIGHT; break;
        case SDL_GAMEPAD_BUTTON_EAST: key = SDLK_ESCAPE; break;
        default: break;
        }
    }
    switch (key) {
    case SDLK_ESCAPE: return false;
    case SDLK_SPACE:
        run.still = !run.still;
        send_input(run.input_fd, INPUT_OPTION, OPTION_PAUSE, run.still);
        break;
    case SDLK_LEFT: replay_speed(run.speed / 2); break;
    case SDLK_RIGHT: replay_speed(run.speed * 2); break;
    default: return true;
    }
    replay_notice();
    return true;
}

static void handle_event(const SDL_Event *e)
{
    const bool pad = run.pad.pad != NULL;
    bool down;
    switch (e->type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        pad_open(&run.pad, e->gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        pad_close(&run.pad, e->gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP: {
        int button = pad_button_from_sdl(e->gbutton.button);
        if (button >= 0 && pad && e->gbutton.which == SDL_GetGamepadID(run.pad.pad))
            pad_keys_press(&run.pad.keys, button, e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
        break;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (pad && e->gaxis.which == SDL_GetGamepadID(run.pad.pad))
            pad_axis(&run.pad, e->gaxis.axis, e->gaxis.value);
        break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
        if (e->type == SDL_EVENT_KEY_DOWN && e->key.key == SDLK_T && (e->key.mod & SDL_KMOD_ALT)) {
            app.open_map = true;
            break;
        }
        if (e->key.key == SDLK_ESCAPE) {
            if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat) want_map();
            break;
        }
        unsigned vk = virtual_key(e->key.key);
        if (vk) send_key(vk, e->type == SDL_EVENT_KEY_DOWN);
        if (vk && e->type == SDL_EVENT_KEY_DOWN) pad_keys_typed(&run.pad.keys, vk);
        break;
    }
    case SDL_EVENT_MOUSE_MOTION:
        send_pointer(app.renderer, run.input_fd, run.o->eyes, run.width, e->motion.x, e->motion.y);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        unsigned vk = e->button.button == SDL_BUTTON_LEFT ? 1
                    : e->button.button == SDL_BUTTON_RIGHT ? 2
                    : e->button.button == SDL_BUTTON_MIDDLE ? 4 : 0;
        down = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
        if (!vk) break;
        /* A resize can move a control under a stationary cursor. */
        if (down)
            send_pointer(app.renderer, run.input_fd, run.o->eyes, run.width, e->button.x, e->button.y);
        run.held[vk] = down;
        send_input(run.input_fd, INPUT_BUTTON, vk, down);
        break;
    }
    default:
        break;
    }
}

static bool save_last(const char *path)
{
    SDL_Surface *shot = NULL;
    bool ok;
    if (app_headset_on()) {
        shot = vr_preview(&(struct vr_picture){0});
        return shot && SDL_SaveBMP(shot, path);
    }
    if (run.live) return true;  /* show_frame has saved it */
    shot = SDL_CreateSurfaceFrom(run.width, run.height, SDL_PIXELFORMAT_RGBA32, run.rgba,
                                 run.width * 4);
    ok = shot && SDL_SaveBMP(shot, path);
    SDL_DestroySurface(shot);
    return ok;
}

static bool loop(void)
{
    const struct flight_options *o = run.o;
    Uint64 shown = 0;
    for (;;) {
        SDL_Event event;
        while (app_hooks.poll(&event)) {
            if (!o->replay) handle_event(&event);
            else if (!replay_event(&event)) return true;
        }
        app_run_menu();
        if (leaving()) return !*SDL_GetError() || app.request != APP_GO_ON;
        if (app.save_state) save_state();
        if (app.to_cockpit && !o->replay) map_order(LIVE_COCKPIT, 0, 0, NULL, 0);
        app.to_cockpit = false;
        if (app.open_map && !o->replay) show_map();
        if (run.ended) return true;
        if (app.request != APP_GO_ON) continue;
        sync_options();
        pad_keys_tick(&run.pad.keys, SDL_GetTicks());
        app_pad_help(run.pad.keys.lb, run.pad.keys.rb);
        move_audio();
        app_headset_frame(NULL);
        /* Swapping waits for the monitor. Without that, 250 pictures in a
         * second are enough. */
        bool smooth = between_steps();
        Uint64 since = SDL_GetTicks() - shown;
        int wait = app_headset_on() ? 1 : !smooth ? 10 : since < 3 ? 4 - (int)since : 1;
        enum received got = run.screen[0] ? GOT_SCREEN : receive_within(wait);
        if (o->replay && run.steps >= o->replay->steps) return true;
        if (got == GOT_END) {
            if (*SDL_GetError()) return false;
            if (run.count && !o->max_frames) return true;
            return SDL_SetError("The game did not start. The terminal has more about it.");
        }
        if (got == GOT_SCREEN && !native_screen() && app.request != APP_LOAD) return true;
        if (got != GOT_FRAME) {
            if (got == GOT_NOTHING && run.still && !smooth) {
                if (!show_frame()) return false;
                app_shown();
                continue;
            }
            /* The picture that belongs to a new scene is about to come. */
            if (got != GOT_NOTHING || !smooth || run.scene_new) continue;
            gl_flight_scene_now(app.gl);
            if (!show_frame()) return false;
            shown = SDL_GetTicks();
            continue;
        }
        ++run.count;
        /* The window cannot show all pictures of a fast replay. */
        if (run.speed > 1 && !app_has_script() && SDL_GetTicks() - shown < 16) continue;
        if (between_steps()) gl_flight_scene_now(app.gl);
        shown = SDL_GetTicks();
        bool final = o->max_frames && run.count >= o->max_frames;
        if (final && o->snapshot && run.live && !app_headset_on()) app.snapshot = o->snapshot;
        if (!show_frame()) return false;
        app_shown();
        if (!final) continue;
        app.request = APP_QUIT;
        return !o->snapshot || save_last(o->snapshot) ||
               SDL_SetError("Snapshot unavailable: %s", SDL_GetError());
    }
}

bool flight_run(const struct flight_options *options, int *mission)
{
    memset(&run, 0, sizeof run);
    run.o = options;
    run.speed = 1;
    run.pad.off = options->replay != NULL;
    pad_setup(&run.pad.keys, options->loadout);
    if (options->record) replay_log_free(options->record);
    run.mission = *mission = options->mission;
    run.polygons = run.cockpit = -1;
    run.words = malloc(LIVE_WORDS * sizeof *run.words);
    run.report = malloc(LIVE_WORD_LIMIT * sizeof *run.report);
    app.open_map = app.to_cockpit = false;
    app.save_state = 0;
    if (!run.words || !run.report) return SDL_SetError("out of memory");
    SDL_SyncWindow(app.window);
    SDL_ClearError();
    bool ok = start_runner();
    if (ok) {
        app.menu_opened = menu_opened;
        app.redraw = redraw;
        app.remove_state = remove_state;
        app.menu.can_load = !options->replay;
        app_hooks.free_stick = true;
        if (options->replay)
            app_notice("Replay: Space pauses, Left and Right change the speed, Esc ends");
        pad_refresh(&run.pad);
        ok = loop();
        app_hooks.free_stick = false;
        app_pad_help(false, false);
        app.menu_opened = NULL;
        app.redraw = NULL;
        app.menu.flying = app.menu.can_map = app.menu.viewing = false;
        app.menu.can_save = app.menu.can_load = false;
    }
    if (run.child > 0 && !run.gone) {
        int status = 0;
        kill(run.child, SIGTERM);
        waitpid(run.child, &status, 0);
        /* Its end looks the same if it crashes. */
        if (ok && WIFSIGNALED(status) && (WTERMSIG(status) == SIGSEGV || WTERMSIG(status) == SIGBUS ||
                                          WTERMSIG(status) == SIGILL || WTERMSIG(status) == SIGFPE ||
                                          WTERMSIG(status) == SIGABRT))
            ok = SDL_SetError("The game crashed (signal %d)", WTERMSIG(status));
    }
    while (app.menu.state_count) remove_state(app.menu.states[0]->process);
    if (run.wake_fd) close(run.wake_fd);
    if (run.frames_fd) close(run.frames_fd);
    if (run.input_fd) close(run.input_fd);
    if (run.audio_fd) close(run.audio_fd);
    if (run.pad.pad) SDL_CloseGamepad(run.pad.pad);
    if (app.audio) SDL_ClearAudioStream(app.audio);
    SDL_DestroyTexture(run.texture);
    free(run.pixels);
    free(run.mask);
    free(run.rgba);
    free(run.small_rgba);
    free(run.words);
    if (options->summary) {
        options->summary->ended_by_user =
            ok && (run.ended || app.request == APP_START ||
                   (run.screen[0] && app.request == APP_GO_ON));
        options->summary->has_report = run.has_report;
        if (run.has_report && run.report) {
            memcpy(options->summary->report, run.report, sizeof options->summary->report);
        } else {
            memset(options->summary->report, 0, sizeof options->summary->report);
        }
        options->summary->steps = run.steps;
    }
    free(run.report);
    free(run.scene);
    free(run.panel);
    if (app.gl) gl_flight_window_cockpit(app.gl, false);
    *mission = run.mission;
    vr_forget_scene();
    cursor_mode = 0;
    SDL_SetCursor(SDL_GetDefaultCursor());
    SDL_ShowCursor();
    return ok;
}
