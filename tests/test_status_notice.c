/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#undef NDEBUG
#include "status_notice.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct status_notice status;
static int32_t now[STATUS_WORDS] = {[STATUS_CHAFF] = 80, [STATUS_FLARES] = 1, [STATUS_RELEASE] = 1};
static char text[96];
static uint64_t when;

static void expect_at_once(const char *wanted)
{
    bool said = status_notice_take(&status, 7, now, when, text, sizeof text);
    if (strcmp(text, wanted)) fprintf(stderr, "expected '%s', got '%s'\n", wanted, text);
    assert(!strcmp(text, wanted) && said == (*wanted != 0));
}

static void expect(const char *wanted)
{
    when += 1000;
    expect_at_once(wanted);
}

static bool key(unsigned vk)
{
    bool said = status_notice_key(&status, vk, true, text, sizeof text);
    assert(!status_notice_key(&status, vk, false, text, sizeof text));
    return said;
}

int main(void)
{
    assert(!key(0xba));                         /* nothing is known yet */
    expect("");
    expect("");
    now[STATUS_TRIM_PITCH] = 5;
    expect("Trim: 5 up");
    now[STATUS_TRIM_PITCH] = -32;
    expect("Trim: 32 down (limit)");
    assert(!key(0xdb));
    assert(key(0xdd) && !strcmp(text, "Trim: 32 down (limit)"));
    now[STATUS_TRIM_RUDDER] = 3;
    expect("Rudder trim: 3 left");
    assert(!key(0xdc));
    now[STATUS_TRIM_PITCH] = now[STATUS_TRIM_RUDDER] = 0;
    expect("Trim: centered");
    assert(key(0xdc) && !strcmp(text, "Trim: centered"));
    now[STATUS_TRIM_RUDDER] = 32;
    expect("Rudder trim: 32 left (limit)");
    assert(!key(0xdb));
    assert(!status_notice_key(&status, 0x10, true, text, sizeof text));
    assert(status_notice_key(&status, 0xdb, true, text, sizeof text));
    assert(!strcmp(text, "Rudder trim: 32 left (limit)"));
    assert(!status_notice_key(&status, 0x10, false, text, sizeof text));
    now[STATUS_TRIM_RUDDER] = 0;
    expect("Rudder trim: centered");

    now[STATUS_CHAFF] = 79;
    expect("Chaff: 79 left");
    assert(!key(0xba) && !key(0xde));
    now[STATUS_FLARES] = 0;
    expect("Flares: none left");
    assert(key(0xde) && !strcmp(text, "Flares: none left"));
    now[STATUS_GUN_HIGH] = 1;
    expect("Gun rate: high");
    now[STATUS_AUTOPILOT] = now[STATUS_SAS] = 1;
    expect("Autopilot: on, SAS: on");
    now[STATUS_FLAPS] = 1;                      /* in the next step */
    when += 50;
    expect_at_once("Autopilot: on, SAS: on, Flaps: 1/3");
    expect("");
    now[STATUS_RIPPLE] = 12;
    expect("Ripple count: 12");
    now[STATUS_RELEASE] = 0;
    now[STATUS_RIPPLE] = 99;
    now[STATUS_INTERVAL] = 25;
    expect("Release: jettison");
    now[STATUS_MFD] = 3;                        /* without a name */
    expect("");

    now[STATUS_CHAFF] = 20;                     /* another aircraft */
    assert(!status_notice_take(&status, 8, now, when, text, sizeof text));
    return 0;
}
