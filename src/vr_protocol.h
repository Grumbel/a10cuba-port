/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_VR_PROTOCOL_H
#define A10_VR_PROTOCOL_H

#include "live_frame.h"

/* Shared by the SDL host and the i386 renderer. Either can claim a
 * pending REQUEST. The host can refresh it with a newer pose until
 * the runner claims it and publishes both views together as READY. */
enum { VR_IDLE, VR_REQUEST, VR_BUSY, VR_READY };
/* The private VR pixmap uses quarter-pixel coordinates in signed shorts.
 * Reserve space for the DLL's 1000-entry active edge list per scanline,
 * including the count and terminal span. Only written pages are backed. */
enum { VR_MAX_SIZE = 4096, VR_SPAN_WORDS = 1024 * VR_MAX_SIZE };
enum { VR_WIDTH = 1152, VR_HEIGHT = 870 };    /* largest cockpit art */
enum { VR_PANEL_HEIGHT = 1206 };              /* with what the game shows only when looking down */

struct vr_eye {
    short axes[9];       /* eye axes in seat space, Q14, right/up/forward */
    short offset[3];     /* seat-space translation, Q8 camera units */
    int width, height, center_x, center_y;
    int focal;           /* pixels, positive multiple of four */
};

/* A needle of an instrument in pixels of the art, from INNER to LENGTH away
 * from its centre. The direction is Q14, right and down. */
enum { VR_NEEDLES = 40 };
struct vr_needle { short x, y, dx, dy, inner, length; };

/* The controls that the game can move, in the order of their positions there.
 * One that is unknown has -1. */
enum { SWITCH_HUD_MODE, SWITCH_RELEASE_MODE, SWITCH_FUEL_DOOR, SWITCH_GUN_RATE, SWITCH_MASTER_ARM,
       VR_SWITCHES = 6 };

/* Lamps and lit buttons, and the labels of the 11 weapon stations: the place of
 * one in the game's list, or -1. */
enum { LAMP_GUN_READY, LAMP_STEERING, LAMP_CAUTION, LAMP_STALL, LAMP_R, LAMP_MALF,
       LAMP_AUTOPILOT, LAMP_SAS, LAMP_ECM, LAMP_BRAKE, LAMP_RWR, LAMP_MFD = LAMP_RWR + 5,
       LAMP_HUD = LAMP_MFD + 5, LAMP_STATIONS = LAMP_HUD + 5, VR_STATIONS = 11,
       LAMP_FIRE = LAMP_STATIONS + 4 * VR_STATIONS,     /* left, APU, right */
       LAMP_ATTACK = LAMP_FIRE + 3,     /* the signs for the angle of attack, from the top */
       LAMP_GEAR_DOWN = LAMP_ATTACK + 3, LAMP_GEAR_MOVES = LAMP_GEAR_DOWN + 3,  /* nose, left, right */
       VR_LAMPS = LAMP_GEAR_MOVES + 3 };
struct vr_lamps {
    unsigned lit[(VR_LAMPS + 31) / 32];
    signed char labels[VR_STATIONS + 1];
};

/* Counters. The altitude, without its millions, and the fuel are in tenths. */
enum { DRUM_ALTITUDE, DRUM_FUEL, DRUM_ROUNDS, DRUM_CHAFF, DRUM_FLARES, DRUM_RIPPLE,
       DRUM_INTERVAL, DRUM_RELEASE, VR_DRUMS };

/* Lines from the middle of the radar warning screen. The angle is 0 for ahead and
 * turns to the right, 65536 for 360 degrees. FAR is 256 at the edge, 0 for one
 * that is not there. The same ID is the same one in the next step. */
enum { CONTACT_FIRED = 1, CONTACT_LOCKED = 2, VR_CONTACTS = 16 };
enum { RADAR_CONTACT = 0xf2, RADAR_FIRED = 0xf4 };
struct vr_contact { unsigned short angle, id, far, kind; };

/* What the pilot holds, from -127 to 127: stick to the left and back, left
 * pedal, throttles open. */
enum { CONTROL_ROLL, CONTROL_PITCH, CONTROL_RUDDER, CONTROL_THROTTLE_LEFT, CONTROL_THROTTLE_RIGHT,
       VR_CONTROLS = 6 };

/* Angles have 65536 for 360 degrees. The last two are the force that the pilot
 * feels from the airplane, to its right and up, in units of the game. */
enum { HORIZON_KNOWN, HORIZON_PITCH, HORIZON_ROLL, HORIZON_COMPASS, HORIZON_RIGHT, HORIZON_UP, VR_HORIZON };

struct vr_mailbox {
    unsigned state;
    struct vr_eye eyes[2];
    /* A nonzero count selects a live_frame.h polygon stream. Otherwise
     * each row starts with a count, then {right edge:16, colour:16}. */
    unsigned live_count[2];
    /* The host can do without them if it draws the scene (scene_frame.h) by
     * itself. The runner then says that it has LEFT_OUT both. */
    int want_scene, left_out;
    union {
        unsigned spans[VR_SPAN_WORDS];
        unsigned words[LIVE_WORDS];
    } world[2];
    unsigned char palette[1024];
    /* The cockpit art of the mission's screen size, rows without gaps. It
     * begins PANEL_TOP pixels above the middle of the view. */
    unsigned char panel[VR_WIDTH * VR_PANEL_HEIGHT];
    unsigned char mask[VR_WIDTH * VR_PANEL_HEIGHT];
    int panel_width, panel_height, panel_top, panel_focal;
    int panel_glass;            /* whether the HUD has its glass */
    /* The host can say that it draws the cockpit by itself. Then it gets the
     * needles, which are not in the art. That and its mask are PANEL_LEFT_OUT
     * unless they have marks over the view. Each needle keeps its place in the
     * list. One without a length is not shown. */
    int want_cockpit, panel_left_out, needle_count;
    struct vr_needle needles[VR_NEEDLES];
    short switches[VR_SWITCHES];
    int drums[VR_DRUMS];
    short controls[VR_CONTROLS];
    struct vr_lamps lamps;
    struct vr_contact contacts[VR_CONTACTS];
    short horizon[VR_HORIZON];
};

static inline int vr_valid_eye(const struct vr_eye *eye)
{
    return eye->width > 0 && eye->width <= VR_MAX_SIZE && !(eye->width & 7) &&
           eye->height > 0 && eye->height <= VR_MAX_SIZE && !(eye->height & 7) &&
           eye->center_x >= 0 && eye->center_x <= eye->width &&
           eye->center_y >= 0 && eye->center_y <= eye->height &&
           eye->focal >= 4 && eye->focal <= 32764 && !(eye->focal & 3);
}

static inline int vr_claim(struct vr_mailbox *box)
{
    unsigned expected = VR_REQUEST;
    return __atomic_compare_exchange_n(&box->state, &expected, VR_BUSY,
                                       0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

static inline int vr_round(int value, int scale)
{
    return (value + (value < 0 ? -scale / 2 : scale / 2)) / scale;
}

/* Compose the two world-to-camera bases. Keep the fractional translation
 * through the dot product so small IPDs survive diagonal headings. */
static inline void vr_transform(const struct vr_eye *eye, const short base[9],
                                short axes[9], int delta[3])
{
    for (int col = 0; col < 3; ++col) {
        int position = 0;
        for (int i = 0; i < 3; ++i)
            position += eye->offset[i] * base[i * 3 + col];
        delta[col] = vr_round(position, 16384 * 256);
        for (int row = 0; row < 3; ++row) {
            int sum = 0;
            for (int i = 0; i < 3; ++i)
                sum += eye->axes[row * 3 + i] * base[i * 3 + col];
            axes[row * 3 + col] = (short)vr_round(sum, 16384);
        }
    }
}
#endif
