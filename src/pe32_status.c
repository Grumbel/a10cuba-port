/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "pe32_status.h"
#include "status_frame.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

/* Addresses in A10Sim.dll, and where things are in its objects
 * (docs/renderer-vr.md). */
enum { LOCAL_PERSON = 0xc32a8, FIND_PERSON = 0x74cd0, PERSON_AIRCRAFT = 6, A10_CLASS = 0x9bbf8 };
enum { NUMBER = 0x40, FLAGS = 0x188, MORE_FLAGS = 0x189, RELEASE = 0x215, RIPPLE = 0x21a, INTERVAL = 0x21c,
       CHAFF = 0x22e, FLARES = 0x230, TRIM_PITCH = 0x243, TRIM_RUDDER = 0x244, FLAPS = 0x246,
       GEAR = 0x2b6, HUD_MODE = 0x4c4, HUD_OPTIONS = 0x4c5, MFD = 0x4ca };

static u32 message[3 + STATUS_WORDS];
static int sent;

static u32 load(const u8 *at)
{
    return *(const u32 __attribute__((aligned(1), may_alias)) *)at;
}

static int load16(const u8 *at)
{
    return *(const int16_t __attribute__((aligned(1), may_alias)) *)at;
}

static const u8 *player_aircraft(const u8 *image)
{
    u32 number = load(image + LOCAL_PERSON);
    if (!number) return 0;
    const u8 *person = (const u8 *)((u32 (__attribute__((cdecl)) *)(u32))(u32)(image + FIND_PERSON))(number);
    const u8 *aircraft = person ? (const u8 *)load(person + PERSON_AIRCRAFT) : 0;
    /* Others are smaller. */
    return aircraft && load(aircraft) == (u32)(image + A10_CLASS) ? aircraft : 0;
}

void pe32_status_loaded(void)
{
    sent = 0;
}

const u32 *pe32_status_step(const u8 *image, u32 *size)
{
    const u8 *a = image ? player_aircraft(image) : 0;
    if (!a) return 0;
    const int now[STATUS_WORDS] = {
        [STATUS_TRIM_PITCH] = (signed char)a[TRIM_PITCH],
        [STATUS_TRIM_RUDDER] = (signed char)a[TRIM_RUDDER],
        [STATUS_CHAFF] = load16(a + CHAFF),
        [STATUS_FLARES] = load16(a + FLARES),
        [STATUS_GUN_HIGH] = (a[FLAGS] & 0x10) != 0,
        [STATUS_MASTER_ARM] = (a[FLAGS] & 8) != 0,
        [STATUS_AUTOPILOT] = a[FLAGS] & 1,
        [STATUS_TACAN] = (a[FLAGS] & 2) != 0,
        [STATUS_SAS] = (a[MORE_FLAGS] & 2) != 0,
        [STATUS_ECM] = a[MORE_FLAGS] & 1,
        /* The sign is the direction. Up, it ends at 0. */
        [STATUS_GEAR_DOWN] = (signed char)a[GEAR] > 0,
        [STATUS_FLAPS] = (a[FLAPS] + 1) / 42,      /* 0, 42, 85 or 127 */
        [STATUS_HUD_MODE] = a[HUD_MODE],
        [STATUS_RELEASE] = a[RELEASE],
        [STATUS_RIPPLE] = load16(a + RIPPLE),
        [STATUS_INTERVAL] = load16(a + INTERVAL),
        [STATUS_RADAR_ALTITUDE] = !(a[HUD_OPTIONS] & 4),
        [STATUS_MFD] = a[MFD],
    };
    int same = sent && message[2] == load(a + NUMBER);
    for (u32 i = 0; i < STATUS_WORDS; ++i) {
        same &= message[3 + i] == (u32)now[i];
        message[3 + i] = (u32)now[i];
    }
    if (same) return 0;
    message[0] = STATUS_FRAME;
    message[1] = STATUS_WORDS;
    message[2] = load(a + NUMBER);
    sent = 1;
    *size = sizeof message / sizeof *message;
    return message;
}
