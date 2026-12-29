/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

/* SDL3 front end for the i386 PE runner. It starts the runner (through
 * qemu-i386 unless --no-qemu is given), shows the 8-bit frames the runner
 * writes to a pipe, and sends keyboard/mouse state back on a second pipe. */

#define _GNU_SOURCE
#include <SDL3/SDL.h>

#include "gamepad_map.h"
#include "live_frame.h"
#include "model_gl.h"
#include "ui_layout.h"
#include "ui_screens.h"
#include "screen_tiers.h"
#include "stereo.h"
#include "vr.h"
#include <sys/mman.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

enum {
    INPUT_KEY = 1, INPUT_MOVE = 2, INPUT_BUTTON = 3,
    INPUT_JOY_AXIS = 4, INPUT_JOY_BUTTON = 5, INPUT_JOY_PRESENT = 6, INPUT_UI_RESULT = 7,
    INPUT_SCREEN = 8,
    MAX_FRAME = 4096
};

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
        fprintf(stderr, "sdl_host: cursor: %s\n", SDL_GetError());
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

static void send_input(int fd, uint32_t type, uint32_t a, uint32_t b)
{
    uint32_t rec[4] = {type, a, b, 0};
    while (write(fd, rec, sizeof rec) < 0) {
        if (errno == EINTR) continue;
        /* The runner waits for a reply with the frame pipe idle. Dropping
         * it when the input pipe is full would stall both processes. */
        if (errno != EAGAIN || type != INPUT_UI_RESULT) return;
        struct pollfd out = {fd, POLLOUT, 0};
        if (poll(&out, 1, -1) < 0 && errno != EINTR) return;
    }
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

static void send_window_size(SDL_Window *window, int fd, unsigned eyes)
{
    int w, h;
    if (SDL_GetWindowSizeInPixels(window, &w, &h) && w > 0 && h > 0)
        send_input(fd, INPUT_SCREEN, (unsigned)w / eyes, (unsigned)h);
}

static void send_pointer(SDL_Renderer *renderer, int fd, int eyes, int width, float x, float y)
{
    SDL_RenderCoordinatesFromWindow(renderer, x, y, &x, &y);
    if (eyes == 2 && x >= width / 2) x -= width / 2;
    send_input(fd, INPUT_MOVE, (uint32_t)(x < 0 ? 0 : x), (uint32_t)(y < 0 ? 0 : y));
}

/* SDL gamepad bridge: sticks become joystick axes, buttons become keys. */
struct pad_state {
    SDL_Gamepad *pad;
    int input_fd;
    int lb, rb;
    unsigned held_vk[GP_BUTTON_COUNT];   /* key sent for each held button */
    unsigned throttle_vk;                /* +/- key held by the right stick */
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

static void pad_press(struct pad_state *st, int button, int down)
{
    if (button == GP_LB) { st->lb = down; return; }
    if (button == GP_RB) { st->rb = down; return; }
    if (down) {
        unsigned vk = gamepad_vk(button, st->lb, st->rb);
        if (!vk || st->held_vk[button]) return;
        st->held_vk[button] = vk;
        send_input(st->input_fd, INPUT_KEY, vk, 1);
    } else if (st->held_vk[button]) {
        send_input(st->input_fd, INPUT_KEY, st->held_vk[button], 0);
        st->held_vk[button] = 0;
    }
    if (button == GP_RT || button == GP_LT) {
        send_input(st->input_fd, INPUT_JOY_BUTTON, button == GP_RT ? 0 : 1, (uint32_t)down);
    }
}

static void pad_axis(struct pad_state *st, int axis, Sint16 value)
{
    switch (axis) {
    case SDL_GAMEPAD_AXIS_LEFTX:
        send_input(st->input_fd, INPUT_JOY_AXIS, 0, gamepad_axis_value(value)); break;
    case SDL_GAMEPAD_AXIS_LEFTY:
        send_input(st->input_fd, INPUT_JOY_AXIS, 1, gamepad_axis_value(value)); break;
    case SDL_GAMEPAD_AXIS_RIGHTX:
        send_input(st->input_fd, INPUT_JOY_AXIS, 3, gamepad_axis_value(value)); break;
    case SDL_GAMEPAD_AXIS_RIGHTY: {
        unsigned vk = value < -16000 ? 0x6b : value > 16000 ? 0x6d : 0; /* KP + / - */
        if (vk != st->throttle_vk) {
            if (st->throttle_vk) send_input(st->input_fd, INPUT_KEY, st->throttle_vk, 0);
            if (vk) send_input(st->input_fd, INPUT_KEY, vk, 1);
            st->throttle_vk = vk;
        }
        break;
    }
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
        pad_press(st, GP_LT, value > 16000); break;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
        pad_press(st, GP_RT, value > 16000); break;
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
    int b;
    if (!st->pad || SDL_GetGamepadID(st->pad) != id) return;
    for (b = 0; b < GP_BUTTON_COUNT; b++) pad_press(st, b, 0);
    pad_axis(st, SDL_GAMEPAD_AXIS_RIGHTY, 0);
    SDL_CloseGamepad(st->pad);
    st->pad = NULL;
    st->lb = st->rb = 0;
    send_input(st->input_fd, INPUT_JOY_PRESENT, 0, 0);
}

/* Native dialogs run their own event loops. Recheck connections and sample
 * held sticks even if the dialog consumed the add or axis motion event. */
static void pad_refresh(struct pad_state *st)
{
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

static int usage(const char *program, int status)
{
    fprintf(status ? stderr : stdout,
            "Usage: %s [OPTIONS]\n"
            "Plays the original A-10 Cuba! (A10Cuba.exe, A10Sim.dll) in the i386\n"
            "runner and shows it in an SDL window. The a10cuba launcher\n"
            "(nix run .#a10cuba) prepares the game files and starts this host;\n"
            "it passes these options on.\n"
            "\n"
            "Display:\n"
            "  --fullscreen       fill the desktop at its aspect ratio\n"
            "  --screen auto|WxH  initial window size (auto uses --scale)\n"
            "                     Resize in flight to change the 3D view. The\n"
            "                     cockpit stays centred at the art resolution\n"
            "                     chosen for the mission (480, 624, 768 or 870\n"
            "                     lines). The game supports up to 2040 columns.\n"
            "  --scale N          window size 640x480 * N (default 2)\n"
            "  --vr               follow OpenXR resolution, Ctrl+R to recenter. The desktop\n"
            "                     view cycles with Ctrl+M.\n"
            "  --vr-mirror MODE   desktop view: left, right, both, or 2d cockpit\n"
            "                     (default 2d with --vr, both with --vr-sim)\n"
            "  --vr-sim Y,P,R[,WxH]  preview yaw,pitch,roll in degrees without a headset\n"
            "                     optional size per eye, default 864x864, maximum 4096x4096\n"
            "  --opengl           draw live flight polygons in OpenGL 3.3 (desktop or VR)\n"
            "  --stereo           side-by-side views (default 1280x480, scale 1)\n"
            "                     --screen sets the whole window, both eyes together\n"
            "  --eye-offset N     enable stereo with -128 to 128 camera units per eye\n"
            "                     (default 16, negative for cross-eye, 0 to compare)\n"
            "\n"
            "Game:\n"
            "  --game-dir DIR     directory with A10Cuba.exe and A10Sim.dll\n"
            "                     (default $A10_CUBA_DATA_DIR or ./data/disc/A-10Cuba)\n"
            "  --mission N        start mission N right away (1-16: 4 training\n"
            "                     missions, then 12); default: the mission screen\n"
            "  --ui-dir DIR       bitmaps for the native mission and weapons screens\n"
            "  --theater-dir DIR  titles and briefings of a Mac theater\n"
            "                     (default $A10_CUBA_UI_DIR); without them the\n"
            "                     original dialogs are used\n"
            "\n"
            "Development:\n"
            "  --runner PATH      i386 runner (default $A10_PE32_NATIVE_BIN or\n"
            "                     ./build/a10-pe32-native)\n"
            "  --no-qemu          run the runner directly, not under qemu-i386\n"
            "  --max-frames N     quit after N frames\n"
            "  --snapshot FILE    save the last frame as BMP\n"
            "  -h, --help         show this help\n"
            "\n"
            "Examples:\n"
            "  %s --fullscreen\n"
            "  %s --screen 1920x1080 --mission 1\n",
            program, program, program);
    return status;
}

int main(int argc, char **argv)
{
    const char *runner = getenv("A10_PE32_NATIVE_BIN");
    const char *game_dir = getenv("A10_CUBA_DATA_DIR");
    const char *snapshot = NULL;
    const char *ui_dir = getenv("A10_CUBA_UI_DIR");
    int ui_demo = 0;
    const char *screen = "auto";
    unsigned screen_w = 0, screen_h = 0;
    char screen_arg[24];
    int win_w, win_h;
    int mission = 0, use_qemu = 1, max_frames = 0, scale = 0, frames = 0, status = 1;
    bool opengl = false;
    GlView *flight = NULL;
    uint32_t *words = NULL;
    uint8_t *mask = NULL;
    int stereo_enabled = 0, eye_offset = A10_EYE_OFFSET;
    char offset_arg[12];
    int vr_enabled = 0, vr_fd = -1;
    const char *simulation = NULL;
    const char *mirror_arg = NULL;
    static const char *const mirrors[] = {"2d", "left", "right", "both"};
    enum vr_mirror mirror = VR_MIRROR_2D;
    struct vr_mailbox *mailbox = NULL;
    int fullscreen = 0;
    unsigned want_w, want_h;
    SDL_WindowFlags window_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    int frame_pipe[2], input_pipe[2], audio_pipe[2];
    SDL_AudioStream *audio = NULL;
    pid_t child;
    struct pad_state pad = {0};
    SDL_Window *window = NULL;
    SDL_Renderer *renderer = NULL;
    SDL_Texture *texture = NULL;
    uint8_t *pixels = NULL;
    uint32_t *rgba = NULL;
    int width = 0, height = 0;

    runner = runner ? runner : "./build/a10-pe32-native";
    game_dir = game_dir ? game_dir : "./data/disc/A-10Cuba";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--runner") && i + 1 < argc) runner = argv[++i];
        else if (!strcmp(argv[i], "--game-dir") && i + 1 < argc) game_dir = argv[++i];
        else if (!strcmp(argv[i], "--no-qemu")) use_qemu = 0;
        else if (!strcmp(argv[i], "--max-frames") && i + 1 < argc) max_frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--snapshot") && i + 1 < argc) snapshot = argv[++i];
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) {
            scale = atoi(argv[++i]);
            if (scale < 1) scale = 1;
        }
        else if (!strcmp(argv[i], "--vr") && !simulation) vr_enabled = 1;
        else if (!strcmp(argv[i], "--vr-sim") && !vr_enabled && i + 1 < argc) {
            vr_enabled = 1;
            simulation = argv[++i];
        }
        else if (!strcmp(argv[i], "--vr-mirror") && i + 1 < argc) mirror_arg = argv[++i];
        else if (!strcmp(argv[i], "--opengl")) opengl = true;
        else if (!strcmp(argv[i], "--stereo")) {
            stereo_enabled = 1;
        }
        else if (!strcmp(argv[i], "--eye-offset") && i + 1 < argc) {
            stereo_enabled = 1;
            if (!a10_parse_eye_offset(argv[++i], &eye_offset)) {
                fprintf(stderr, "sdl_host: --eye-offset must be an integer from -128 to 128\n");
                return 2;
            }
        }
        else if (!strcmp(argv[i], "--mission") && i + 1 < argc) mission = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--ui-snapshot") && i + 1 < argc) ui_snapshot_path = argv[++i];
        else if (!strcmp(argv[i], "--ui-demo") && i + 1 < argc) ui_demo = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--ui-dir") && i + 1 < argc) ui_dir = argv[++i];
        else if (!strcmp(argv[i], "--theater-dir") && i + 1 < argc) ui_theater_dir = argv[++i];
        else if (!strcmp(argv[i], "--screen") && i + 1 < argc) screen = argv[++i];
        else if (!strcmp(argv[i], "--fullscreen")) fullscreen = 1;
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) return usage(argv[0], 0);
        else return usage(argv[0], 2);
    }
    if (opengl && stereo_enabled) {
        fprintf(stderr, "--opengl does not support --stereo or --eye-offset.\n");
        return 2;
    }
    if (vr_enabled && stereo_enabled) {
        fprintf(stderr, "OpenXR supplies both eye poses. Omit --stereo and --eye-offset in VR.\n");
        return 2;
    }
    if (mirror_arg) {
        if (!vr_enabled) {
            fprintf(stderr, "--vr-mirror requires --vr or --vr-sim.\n");
            return 2;
        }
        size_t i = 0;
        while (i < SDL_arraysize(mirrors) && strcmp(mirrors[i], mirror_arg)) ++i;
        if (i == SDL_arraysize(mirrors)) {
            fprintf(stderr, "--vr-mirror expects left, right, both, or 2d.\n");
            return 2;
        }
        mirror = (enum vr_mirror)i;
    } else if (simulation) mirror = VR_MIRROR_BOTH;
    const unsigned eyes = stereo_enabled ? 2 : 1;
    if (!scale) scale = eyes == 2 ? 1 : 2;
    if (mission < 0) return usage(argv[0], 2);
    want_w = eyes * 640u * (unsigned)scale;
    want_h = 480u * (unsigned)scale;
    if (strcmp(screen, "auto") &&
        (!a10_screen_parse(screen, &want_w, &want_h) || want_w < 640 || want_h < 480)) {
        fprintf(stderr, "sdl_host: --screen must be auto or WxH, at least 640x480\n");
        return 2;
    }
    win_w = (int)want_w;
    win_h = (int)want_h;
    if (fullscreen) {
        /* Pick the initial cockpit art from the desktop in auto mode. */
        const SDL_DisplayMode *mode;
        window_flags |= SDL_WINDOW_FULLSCREEN;
        if (SDL_Init(SDL_INIT_VIDEO) &&
            (mode = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay()))) {
            float density = mode->pixel_density > 0 ? mode->pixel_density : 1.0f;
            win_w = mode->w;
            win_h = mode->h;
            if (!strcmp(screen, "auto")) {
                want_w = (unsigned)((float)mode->w * density);
                want_h = (unsigned)((float)mode->h * density);
            }
        } else {
            fprintf(stderr, "sdl_host: no desktop size (%s), using %ux%u\n",
                    SDL_GetError(), want_w, want_h);
        }
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
    /* The game renders at the size that fits; the window scales it up. */
    a10_screen_for_window(want_w / eyes, want_h, &screen_w, &screen_h);
    if (vr_enabled) {
        screen_w = VR_WIDTH;
        screen_h = VR_HEIGHT;
    }
    snprintf(screen_arg, sizeof screen_arg, "%ux%u", screen_w, screen_h);
    if (ui_demo && ui_dir) {
        /* Test aid: run one native screen without the game (--ui-demo
         * SCREEN, with --mission as its argument). */
        SDL_Window *w;
        SDL_Renderer *r;
        int value = 0, sel[UI_STATIONS], fuel = 0, accepted = 0, rc = 1;
        if (!SDL_Init(SDL_INIT_VIDEO) ||
            !(w = SDL_CreateWindow("A-10 Cuba!", 640 * scale, 480 * scale, SDL_WINDOW_RESIZABLE)) ||
            !(r = SDL_CreateRenderer(w, NULL))) {
            fprintf(stderr, "SDL: %s\n", SDL_GetError());
            return 1;
        }
        SDL_SetRenderLogicalPresentation(r, 640, 480, SDL_LOGICAL_PRESENTATION_LETTERBOX);
        if (ui_demo == UI_SCREEN_WEAPONS) {
            ui_weapons_default(game_dir, mission, sel, &fuel);
            rc = ui_weapons_screen(r, ui_dir, game_dir, mission, sel, &fuel, &accepted);
        } else if (ui_demo == UI_SCREEN_PAUSE_MAP) {
            rc = ui_pause_map_screen(r, ui_dir, mission, &value);
        } else {
            rc = ui_mission_screen(r, ui_dir, mission, &value);
        }
        printf("screen %d rc=%d value=%d accepted=%d\n", ui_demo, rc, value, accepted);
        return rc == 1 ? 0 : 1;
    }

    if (pipe(frame_pipe) < 0 || pipe2(input_pipe, O_NONBLOCK) < 0 ||
        pipe2(audio_pipe, O_NONBLOCK) < 0) {
        perror("pipe");
        return 1;
    }
    /* Reserve descriptors 3 through 6 for the runner. */
    for (int i = 0; i < 2; i++) {
        int moved = fcntl(frame_pipe[i], F_DUPFD, 10);
        close(frame_pipe[i]);
        frame_pipe[i] = moved;
        moved = fcntl(input_pipe[i], F_DUPFD, 10);
        close(input_pipe[i]);
        input_pipe[i] = moved;
        moved = fcntl(audio_pipe[i], F_DUPFD, 10);
        close(audio_pipe[i]);
        audio_pipe[i] = moved;
    }
    if (vr_enabled) {
        vr_fd = memfd_create("a10-vr", 0);
        if (vr_fd < 0 || ftruncate(vr_fd, sizeof *mailbox) ||
            (mailbox = mmap(NULL, sizeof *mailbox, PROT_READ | PROT_WRITE,
                            MAP_SHARED, vr_fd, 0)) == MAP_FAILED) {
            perror("VR mailbox");
            return 1;
        }
    }
    signal(SIGPIPE, SIG_IGN);
    child = fork();
    if (child < 0) {
        perror("fork");
        return 1;
    }
    if (child == 0) {
        char exe[4096], dll[4096], fd_out[16], fd_in[16], fd_audio[16], mission_arg[16];
        /* The runner side of the input pipe must stay blocking-agnostic. */
        if (vr_enabled && vr_fd != 6) {
            if (dup2(vr_fd, 6) < 0) _exit(127);
            close(vr_fd);
        }
        dup2(frame_pipe[1], 3);
        dup2(input_pipe[0], 4);
        close(frame_pipe[0]); close(frame_pipe[1]);
        close(input_pipe[0]); close(input_pipe[1]);
        dup2(audio_pipe[1], 5);
        close(audio_pipe[0]); close(audio_pipe[1]);
        snprintf(exe, sizeof exe, "%s/A10Cuba.exe", game_dir);
        snprintf(dll, sizeof dll, "%s/A10Sim.dll", game_dir);
        snprintf(fd_out, sizeof fd_out, "3");
        snprintf(fd_in, sizeof fd_in, "4");
        snprintf(fd_audio, sizeof fd_audio, "5");
        snprintf(mission_arg, sizeof mission_arg, "%d", mission);
        {
            /* qemu-i386 RUNNER ... or RUNNER ...; --mission only when asked. */
            const char *argv_out[24];
            int n = 0;
            if (use_qemu) argv_out[n++] = "qemu-i386";
            argv_out[n++] = runner;
            argv_out[n++] = exe; argv_out[n++] = dll;
            argv_out[n++] = "--run-entry"; argv_out[n++] = "--auto-accept";
            argv_out[n++] = "--frame-fd"; argv_out[n++] = fd_out;
            argv_out[n++] = "--input-fd"; argv_out[n++] = fd_in;
            argv_out[n++] = "--sync-gamepad";
            argv_out[n++] = "--audio-fd"; argv_out[n++] = fd_audio;
            if (mission > 0) { argv_out[n++] = "--mission"; argv_out[n++] = mission_arg; }
            argv_out[n++] = "--screen"; argv_out[n++] = screen_arg;
            if (!vr_enabled) argv_out[n++] = "--resizable";
            if (opengl) argv_out[n++] = "--opengl";
            if (vr_enabled) {
                argv_out[n++] = "--vr-fd"; argv_out[n++] = "6";
            } else if (eyes == 2) {
                snprintf(offset_arg, sizeof offset_arg, "%d", eye_offset);
                argv_out[n++] = "--eye-offset"; argv_out[n++] = offset_arg;
            }
            argv_out[n] = NULL;
            execvp(argv_out[0], (char *const *)argv_out);
        }
        perror("exec runner");
        _exit(127);
    }
    close(frame_pipe[1]);
    close(input_pipe[0]);
    close(audio_pipe[1]);
    if (vr_fd >= 0) close(vr_fd);

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_AUDIO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        goto done;
    }
    if (opengl || vr_enabled) {
        /* Menus use SDL's context. Flight and VR share a separate one. */
        window = SDL_CreateWindow("A-10 Cuba!", win_w, win_h, window_flags | SDL_WINDOW_OPENGL);
        renderer = window ? SDL_CreateRenderer(window, "opengl") : NULL;
    }
    if (opengl) {
        flight = renderer ? gl_flight_open(window, vr_enabled) : NULL;
        if (!flight) {
            fprintf(stderr, "OpenGL flight startup: %s\n", SDL_GetError());
            goto done;
        }
        words = malloc(LIVE_WORDS * sizeof *words);
        if (!words) goto done;
        fprintf(stderr, "OpenGL flight: %s\n", gl_view_detail(flight));
    }
    if (vr_enabled) {
        if (!renderer || !vr_open(window, mailbox, simulation, flight)) {
            fprintf(stderr, "VR startup: %s\n", SDL_GetError());
            goto done;
        }
        vr_set_mirror(mirror);
        ui_frame_hook = vr_frame;
    }
    {
        /* Audio is optional: without a device the game simply runs silent. */
        SDL_AudioSpec spec = { SDL_AUDIO_S16, 2, 44100 };
        audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec,
                                          NULL, NULL);
        if (audio) SDL_ResumeAudioStreamDevice(audio);
        else fprintf(stderr, "sdl_host: no audio: %s\n", SDL_GetError());
    }
    pad.input_fd = input_pipe[1];
    pad_refresh(&pad);
    for (;;) {
        uint32_t header[3];
        unsigned char palette[1024];
        SDL_Event event;
        bool resized = false;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) {
                status = 0;
                goto done;
            }
            if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED && !vr_enabled) {
                resized = true;
            } else if (event.type == SDL_EVENT_GAMEPAD_ADDED) {
                pad_open(&pad, event.gdevice.which);
            } else if (event.type == SDL_EVENT_GAMEPAD_REMOVED) {
                pad_close(&pad, event.gdevice.which);
            } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
                       event.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
                int button = pad_button_from_sdl(event.gbutton.button);
                if (button >= 0 && pad.pad && event.gbutton.which == SDL_GetGamepadID(pad.pad)) {
                    pad_press(&pad, button, event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
                }
            } else if (event.type == SDL_EVENT_GAMEPAD_AXIS_MOTION &&
                       pad.pad && event.gaxis.which == SDL_GetGamepadID(pad.pad)) {
                pad_axis(&pad, event.gaxis.axis, event.gaxis.value);
            } else if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) {
                if (vr_enabled && event.key.key == SDLK_R && (event.key.mod & SDL_KMOD_CTRL)) {
                    if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) vr_recenter();
                    continue;
                }
                if (vr_enabled && event.key.key == SDLK_M && (event.key.mod & SDL_KMOD_CTRL)) {
                    if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
                        mirror = (enum vr_mirror)((mirror + 1) % SDL_arraysize(mirrors));
                        vr_set_mirror(mirror);
                        fprintf(stderr, "VR mirror: %s\n", mirrors[mirror]);
                    }
                    continue;
                }
                unsigned vk = virtual_key(event.key.key);
                if (vk) {
                    send_input(input_pipe[1], INPUT_KEY, vk, event.type == SDL_EVENT_KEY_DOWN);
                }
            } else if (event.type == SDL_EVENT_MOUSE_MOTION && renderer) {
                send_pointer(renderer, input_pipe[1], eyes, width, event.motion.x, event.motion.y);
            } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                       event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                unsigned vk = event.button.button == SDL_BUTTON_LEFT ? 1
                            : event.button.button == SDL_BUTTON_RIGHT ? 2
                            : event.button.button == SDL_BUTTON_MIDDLE ? 4 : 0;
                if (vk) {
                    /* A resize can move a control under a stationary cursor. */
                    if (renderer && event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
                        send_pointer(renderer, input_pipe[1], eyes, width, event.button.x, event.button.y);
                    send_input(input_pipe[1], INPUT_BUTTON, vk,
                               event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
                }
            }
        }
        if (resized && window) {
            send_window_size(window, input_pipe[1], eyes);
            if (width && height) fit_frame(renderer, width, height, eyes);
        }
        for (;;) {
            unsigned char pcm[16384];
            ssize_t got = read(audio_pipe[0], pcm, sizeof pcm);
            if (got <= 0) break;
            /* Keep latency bounded if the runner outpaces the device. */
            if (audio && SDL_GetAudioStreamQueued(audio) < 44100 * 4 / 2) {
                SDL_PutAudioStreamData(audio, pcm, (int)got);
            }
        }
        if (vr_enabled) {
            if (!vr_frame(NULL)) {
                fprintf(stderr, "VR frame: %s\n", SDL_GetError());
                break;
            }
            struct pollfd in = {frame_pipe[0], POLLIN, 0};
            int ready = poll(&in, 1, 1);
            if (!ready || (ready < 0 && errno == EINTR)) continue;
            if (ready < 0) break;
        }
        if (!read_full(frame_pipe[0], header, sizeof header)) {
            status = frames && (!max_frames || frames >= max_frames) ? 0 : 1;
            break;
        }
        if (header[0] == 0xa10f0003u) {
            if (!read_cursor_message(frame_pipe[0], header)) break;
            apply_host_cursor(window);
            continue;
        }
        if (header[0] == 0xa10f0002u) {
            if (header[1] == UI_SYNC_GAMEPAD) {
                pad_refresh(&pad);
                send_input(input_pipe[1], INPUT_UI_RESULT, UI_SYNC_GAMEPAD, pad.pad != NULL);
                if (pad.pad) {
                    const char *name = SDL_GetGamepadName(pad.pad);
                    fprintf(stderr, "Flight controls: joystick 0 (%s)\n", name ? name : "SDL gamepad");
                } else {
                    fprintf(stderr, "Flight controls: mouse (no SDL gamepad detected)\n");
                }
                continue;
            }
            /* The runner asks for a native screen; answer with the result. */
            int value = -2, got;
            if (!window) {
                window = SDL_CreateWindow("A-10 Cuba!", win_w, win_h, window_flags);
                renderer = window ? SDL_CreateRenderer(window, NULL) : NULL;
                if (!renderer) {
                    fprintf(stderr, "SDL window/renderer: %s\n", SDL_GetError());
                    break;
                }
                apply_host_cursor(window);
            }
            SDL_SetRenderLogicalPresentation(renderer, 640, 480,
                                             SDL_LOGICAL_PRESENTATION_LETTERBOX);
            got = -1;
            if (header[1] == UI_SCREEN_MISSIONS && ui_dir) {
                got = ui_mission_screen(renderer, ui_dir, (int)header[2], &value);
            } else if (header[1] == UI_SCREEN_PAUSE_MAP && ui_dir) {
                got = ui_pause_map_screen(renderer, ui_dir, (int)header[2], &value);
            } else if (header[1] == UI_SCREEN_WEAPONS && ui_dir) {
                static int sel[UI_STATIONS], fuel, loaded = -1;
                int accepted = 0, k, backup[UI_STATIONS], backup_fuel;
                if (loaded != (int)header[2]) {     /* new mission: its default */
                    ui_weapons_default(game_dir, (int)header[2], sel, &fuel);
                    loaded = (int)header[2];
                }
                memcpy(backup, sel, sizeof backup);
                backup_fuel = fuel;
                got = ui_weapons_screen(renderer, ui_dir, game_dir, (int)header[2],
                                        sel, &fuel, &accepted);
                if (got > 0 && !accepted) {
                    memcpy(sel, backup, sizeof sel);
                    fuel = backup_fuel;
                }
                if (got > 0) {
                    for (k = 0; k < UI_STATIONS; k++) {
                        send_input(input_pipe[1], INPUT_UI_RESULT, 0x100u | (uint32_t)k,
                                   (uint32_t)sel[k]);
                    }
                    value = accepted ? 1 : -1;
                }
            }
            if (got == 0) {
                status = 0;
                break;
            }
            /* Native menus run their own event loop. Forward the current
             * size before the reply can start the next mission. */
            if (!vr_enabled) send_window_size(window, input_pipe[1], eyes);
            if (width && height) fit_frame(renderer, width, height, vr_enabled ? 0 : eyes);
            if (got < 0) value = -2;
            pad_refresh(&pad);
            send_input(input_pipe[1], INPUT_UI_RESULT, header[1], (uint32_t)value);
            continue;
        }
        bool live = flight && header[0] == A10_LIVE_FRAME;
        if ((!live && header[0] != 0xa10f0001u) || header[1] == 0 || header[2] == 0 ||
            header[1] > MAX_FRAME || header[2] > MAX_FRAME) {
            fprintf(stderr, "sdl_host: bad frame header\n");
            break;
        }
        if ((int)header[1] != width || (int)header[2] != height) {
            width = (int)header[1];
            height = (int)header[2];
            free(pixels); free(rgba);
            pixels = malloc((size_t)width * height);
            if (flight) {
                free(mask);
                mask = malloc((size_t)width * height);
                if (!mask) break;
            }
            rgba = malloc((size_t)width * height * 4);
            if (texture) SDL_DestroyTexture(texture);
            texture = NULL;
            if (!window) {
                window = SDL_CreateWindow("A-10 Cuba!", win_w, win_h, window_flags);
                renderer = window ? SDL_CreateRenderer(window, NULL) : NULL;
                if (!renderer) {
                    fprintf(stderr, "SDL window/renderer: %s\n", SDL_GetError());
                    break;
                }
                apply_host_cursor(window);
            }
            fit_frame(renderer, width, height, vr_enabled ? 0 : eyes);
            texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
                                        SDL_TEXTUREACCESS_STREAMING, width, height);
            if (!texture || !pixels || !rgba) break;
            SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
        }
        if (!read_full(frame_pipe[0], palette, sizeof palette) ||
            !read_full(frame_pipe[0], pixels, (size_t)width * height)) {
            break;
        }
        if (live) {
            uint32_t info[2];
            SDL_FRect dest;
            if (!read_full(frame_pipe[0], info, sizeof info) ||
                !info[0] || info[0] > LIVE_WORDS || info[1] > 255 ||
                !read_full(frame_pipe[0], words, info[0] * sizeof *words) ||
                !read_full(frame_pipe[0], mask, (size_t)width * height)) {
                fprintf(stderr, "sdl_host: invalid OpenGL frame\n");
                break;
            }
            if (mirror == VR_MIRROR_2D) {
                const char *save = !vr_enabled && frames + 1 == max_frames ? snapshot : NULL;
                if (!SDL_GetRenderLogicalPresentationRect(renderer, &dest) ||
                    gl_flight_present(flight, &dest, width, height, palette, pixels,
                                      mask, info[1], words, info[0], save) != 0) {
                    fprintf(stderr, "OpenGL flight frame: %s\n", SDL_GetError());
                    break;
                }
            }
        } else if (mirror == VR_MIRROR_2D) {
            for (size_t i = 0; i < (size_t)width * height; i++) {
                const unsigned char *c = palette + pixels[i] * 4;
                rgba[i] = 0xff000000u | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
            }
            SDL_UpdateTexture(texture, NULL, rgba, width * 4);
            SDL_RenderClear(renderer);
            SDL_RenderTexture(renderer, texture, NULL, NULL);
            SDL_RenderPresent(renderer);
        }
        frames++;
        if (max_frames && frames >= max_frames) {
            if (snapshot && vr_enabled) {
                SDL_Surface *pair = vr_preview();
                if (!pair || !SDL_SaveBMP(pair, snapshot)) {
                    fprintf(stderr, "VR snapshot unavailable: %s\n", SDL_GetError());
                    break;
                }
            } else if (snapshot && !live) {
                SDL_Surface *s = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_ARGB8888,
                                                       rgba, width * 4);
                if (s) { SDL_SaveBMP(s, snapshot); SDL_DestroySurface(s); }
            }
            status = 0;
            break;
        }
    }
done:
    if (audio) SDL_DestroyAudioStream(audio);
    if (pad.pad) SDL_CloseGamepad(pad.pad);
    kill(child, SIGTERM);
    waitpid(child, NULL, 0);
    free(pixels); free(rgba);
    if (texture) SDL_DestroyTexture(texture);
    free(mask); free(words);
    if (renderer) SDL_DestroyRenderer(renderer);
    if (vr_enabled) {
        vr_close();
        munmap(mailbox, sizeof *mailbox);
    }
    gl_view_destroy(flight);
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
    return status;
}
