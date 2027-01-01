/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_GAMEPAD_MAP_H
#define A10_GAMEPAD_MAP_H

/* The EXE truncates half the WinMM range to 32767. Its unsigned rudder
 * calculation gives a nonzero deflection at 32768. Map SDL's signed
 * stick symmetrically around the game's centre. */
static inline unsigned gamepad_axis_value(int value)
{
    return value < -32767 ? 0u : (unsigned)(value + 32767);
}

/* A stick (-32768 to 32767) with its sensitivity in percent. This is how
 * strongly it acts around the centre; from there a cubic curve leads to the same
 * full deflection, so hard turns remain possible. */
static inline int gamepad_stick_curve(int value, int percent)
{
    const long long full = 32767;
    long long v = value < -32767 ? -32767 : value;
    return (int)((v * percent + v * v * v / (full * full) * (100 - percent)) / 100);
}

/* The default layout of the gamepad, docs/gamepad.md. LB and RB act as shift
 * keys; each layer maps a button to what it does (0 = nothing). Button
 * numbering is independent of SDL so the table can be tested without it. The
 * last four are the directions of the right stick. */
enum gamepad_button {
    GP_A, GP_B, GP_X, GP_Y, GP_BACK, GP_START, GP_LSTICK, GP_RSTICK,
    GP_LB, GP_RB, GP_DUP, GP_DDOWN, GP_DLEFT, GP_DRIGHT, GP_LT, GP_RT,
    GP_SUP, GP_SDOWN, GP_SLEFT, GP_SRIGHT,
    GP_BUTTON_COUNT
};

/* A key of the game: a Windows virtual-key code with these bits, or one of the
 * actions after them. */
enum {
    GP_SHIFT = 0x100,           /* together with this key, as a short press */
    GP_ALT = 0x200,
    GP_REPEAT = 0x400,          /* again and again while the button is held */
    GP_HOLD = 0x800,            /* with GP_SHIFT or GP_ALT: only these are short */
    GP_ACTION = 0x1000,
    GP_LIVE_MAP = GP_ACTION, GP_NEXT_VIEW, GP_REAR_VIEW,
    GP_LAST_STATION, GP_NEXT_STATION, GP_NEXT_RELEASE
};

/* Layer 0 = base, 1 = LB held, 2 = RB held, 3 = LB and RB held. */
static inline unsigned gamepad_action(int button, int lb, int rb)
{
    /* Start opens the port's menu, so it has nothing here. In the base layer
     * the right stick is also the rudder, and its button recenters the
     * headset. What cannot be undone needs both LB and RB. */
    static const unsigned short table[4][GP_BUTTON_COUNT] = {
        {
            [GP_A] = 0x0d, [GP_B] = 0x08, [GP_X] = 0x09, [GP_Y] = 'M',
            [GP_BACK] = GP_LIVE_MAP,
            [GP_DUP] = '0', [GP_DDOWN] = 'G', [GP_DLEFT] = 'F', [GP_DRIGHT] = 'D',
            [GP_LT] = 0x20, [GP_RT] = 0x60,
            [GP_SUP] = 0xbb, [GP_SDOWN] = 0xbd,
        }, {
            [GP_A] = 'A', [GP_B] = 'S', [GP_X] = 'T', [GP_Y] = 'E',
            [GP_BACK] = GP_ALT | 'I', [GP_LSTICK] = 'L', [GP_RSTICK] = GP_ALT | 'C',
            [GP_DUP] = GP_REPEAT | 0xdb, [GP_DDOWN] = GP_REPEAT | 0xdd,
            [GP_DLEFT] = GP_REPEAT | GP_SHIFT | 0xdb, [GP_DRIGHT] = GP_REPEAT | GP_SHIFT | 0xdd,
            [GP_LT] = 'Z', [GP_RT] = 'X',
            [GP_SUP] = GP_REPEAT | 0x21, [GP_SDOWN] = GP_REPEAT | 0x22,
            [GP_SLEFT] = '9', [GP_SRIGHT] = '0',
        }, {
            [GP_A] = 'C', [GP_B] = 0xba, [GP_X] = 0xde, [GP_Y] = GP_NEXT_RELEASE,
            [GP_BACK] = 0x7b, [GP_LSTICK] = '1', [GP_RSTICK] = GP_REAR_VIEW,
            [GP_DUP] = 'H', [GP_DDOWN] = 'W',
            [GP_DLEFT] = GP_LAST_STATION, [GP_DRIGHT] = GP_NEXT_STATION,
            [GP_LT] = GP_HOLD | GP_SHIFT | 0x28, [GP_RT] = GP_HOLD | GP_SHIFT | 0x26,
            [GP_SUP] = 0x26, [GP_SDOWN] = 0x28, [GP_SLEFT] = 0x25, [GP_SRIGHT] = 0x27,
        }, {
            [GP_A] = 0x6a, [GP_B] = 'B', [GP_X] = GP_ALT | 'H', [GP_Y] = GP_ALT | 'J',
            [GP_BACK] = GP_ALT | 'E', [GP_LSTICK] = 0xdc,
            [GP_DUP] = 'N', [GP_DDOWN] = GP_SHIFT | 'N', [GP_DLEFT] = 0x6d, [GP_DRIGHT] = 0x6b,
            [GP_SUP] = 0x26, [GP_SDOWN] = 0x28, [GP_SLEFT] = 0x25, [GP_SRIGHT] = 0x27,
        },
    };
    if (button < 0 || button >= GP_BUTTON_COUNT) {
        return 0;
    }
    return table[(lb ? 1 : 0) | (rb ? 2 : 0)][button];
}

#endif
