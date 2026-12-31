/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "pe32_replay.h"

#include "host_input.h"
#include "pe32_map.h"

typedef uint8_t u8;
typedef uint32_t u32;

/* The input devices of A10Cuba.exe: mouse, keyboard with mouse, joystick. The
 * game calls slot POLL once per step. The 12 bytes from +4 on are then what the
 * simulator sees; the last two are a key and whether it goes down, for this
 * step only. */
enum { BASE = 0x400000, DEVICES = 3, POLL = 0x14, STATE = 4, STATE_WORDS = 3 };
#define KEY 0xffff0000u
static const u32 tables[DEVICES] = {0x44c730, 0x44e0b0, 0x44e4e8};
static const u32 functions[DEVICES] = {0x407b10, 0x407b10, 0x41f1b0};

/* The game starts a mission: call timeGetTime, through the import table. The
 * simulator takes the result as the seed of its random numbers. */
enum { SEED_CALL = 0x41a09b, TIME_IMPORT = 0x466c1c };

typedef void (__attribute__((fastcall)) *poll_function)(u8 *device, u32 unused, u32 tick);

static u32 entries[REPLAY_LIMIT][REPLAY_WORDS], count, next, sent, step, checked;
static u32 held[STATE_WORDS];
static int installed, playing, differs;
static u8 *exe;

static u32 *word(u8 *at)
{
    return (u32 *)(void *)at;
}

static void append(u32 kind, u32 a, u32 b, u32 c)
{
    if (count == REPLAY_LIMIT) return;
    u32 *entry = entries[count++];
    entry[0] = step;
    entry[1] = kind;
    entry[2] = a;
    entry[3] = b;
    entry[4] = c;
}

/* The next entry of the replay if it belongs to this step. */
static const u32 *due(void)
{
    return playing && next < count && entries[next][0] <= step ? entries[next] : 0;
}

static void __attribute__((fastcall)) poll(u8 *device, u32 unused, u32 tick)
{
    u32 *state = word(device + STATE), table = *word(device), i;
    for (i = 0; i < DEVICES - 1 && tables[i] != table;) ++i;
    ((poll_function)functions[i])(device, unused, tick);
    ++step;
    held[2] &= ~(u32)KEY;
    if (playing) {
        const u32 *entry = due();
        if (entry && entry[1] == REPLAY_INPUT) {
            for (i = 0; i < STATE_WORDS; ++i) held[i] = entry[2 + i];
            ++next;
        }
        for (i = 0; i < STATE_WORDS; ++i) state[i] = held[i];
    } else if (state[0] != held[0] || state[1] != held[1] || state[2] != held[2]) {
        for (i = 0; i < STATE_WORDS; ++i) held[i] = state[i];
        append(REPLAY_INPUT, held[0], held[1], held[2]);
    }
}

static u32 seed(void)
{
    const u32 *entry = due();
    if (playing) {
        if (!entry || entry[1] != REPLAY_SEED) return 0;
        ++next;
        return entry[2];
    }
    u32 now = ((u32 (__attribute__((stdcall)) *)(void))(uintptr_t)*word(exe + TIME_IMPORT - BASE))();
    append(REPLAY_SEED, now, 0, 0);
    return now;
}

/* A10Sim.dll draws the 3D view with the random numbers of the simulation, so a
 * wider window or another renderer would change the flight. Give the picture
 * its own. */
enum { VIEW_CALL = 0x4a503, RANDOM = 0xc1c18, RANDOM_WORDS = 0xe0 / 4 };
static u32 *random_state, picture_state[RANDOM_WORDS];
static void (__attribute__((fastcall)) *draw_view)(u8 *view, u32 unused, u8 *camera);

static void swap_random(void)
{
    for (int i = 0; i < RANDOM_WORDS; ++i) {
        u32 other = picture_state[i];
        picture_state[i] = random_state[i];
        random_state[i] = other;
    }
}

static void __attribute__((fastcall)) view(u8 *at, u32 unused, u8 *camera)
{
    swap_random();
    draw_view(at, unused, camera);
    swap_random();
}

int pe32_replay_install(u8 *image, u32 size, u8 *sim, u32 sim_size)
{
    static const u8 call[6] = {0xff, 0x15, 0x1c, 0x6c, 0x46, 0x00};
    u8 *at = image + SEED_CALL - BASE;
    if (size < TIME_IMPORT - BASE + 4) return -1;
    for (u32 i = 0; i < sizeof call; ++i)
        if (at[i] != call[i]) return -1;
    for (int i = 0; i < DEVICES; ++i)
        if (*word(image + tables[i] - BASE + POLL) != functions[i]) return -1;
    if (sim_size < RANDOM + 4 * RANDOM_WORDS || sim[VIEW_CALL] != 0xe8) return -1;
    /* The headset may have a hook there already. */
    draw_view = (void (__attribute__((fastcall)) *)(u8 *, u32, u8 *))(uintptr_t)
        ((u32)(uintptr_t)(sim + VIEW_CALL + 5) + *word(sim + VIEW_CALL + 1));
    *word(sim + VIEW_CALL + 1) = (u32)(uintptr_t)view - (u32)(uintptr_t)(sim + VIEW_CALL + 5);
    random_state = word(sim + RANDOM);
    /* 55 numbers and a pointer to the last one used (0x1006f290). */
    for (int i = 0; i < RANDOM_WORDS - 1; ++i)
        picture_state[i] = i ? picture_state[i - 1] * 0x1df5e0du + 1 : 1;
    picture_state[RANDOM_WORDS - 1] = (u32)(uintptr_t)(random_state + RANDOM_WORDS - 2);
    for (int i = 0; i < DEVICES; ++i)
        *word(image + tables[i] - BASE + POLL) = (u32)(uintptr_t)poll;
    at[0] = 0xe8;               /* call seed; nop */
    *word(at + 1) = (u32)(uintptr_t)seed - (u32)(uintptr_t)(at + 5);
    at[5] = 0x90;
    exe = image;
    installed = 1;
    return 0;
}

u32 *pe32_replay_buffer(void)
{
    return entries[0];
}

void pe32_replay_play(u32 number)
{
    count = number;
    playing = 1;
}

void pe32_replay_orders(void)
{
    const u32 *entry;
    while ((entry = due()) && entry[1] < REPLAY_INPUT) {
        pe32_map_record(entry + 1);
        ++next;
    }
}

void pe32_replay_order(const u32 record[4])
{
    if (installed && !playing) append(record[0], record[1], record[2], record[3]);
}

void pe32_replay_set_width(u32 width)
{
    if (installed && !playing) append(REPLAY_WIDTH, width, 0, 0);
}

u32 pe32_replay_width(void)
{
    const u32 *entry = due();
    if (!entry || entry[1] != REPLAY_WIDTH) return 0;
    ++next;
    return entry[2];
}

int pe32_replay_playing(void)
{
    return playing;
}

const u32 *pe32_replay_step(u8 *image, const u32 **out, u32 *number)
{
    static u32 message[5] = {REPLAY_MESSAGE};
    if (!installed || (!playing && count == REPLAY_LIMIT)) return 0;
    if (step != checked && step % REPLAY_CHECK_STEPS == 0) {
        const u32 *entry = due();
        swap_random();          /* the scan uses some as well */
        u32 sum = pe32_map_sum(image);
        swap_random();
        checked = step;
        if (!playing) append(REPLAY_CHECK, sum, 0, 0);
        else if (!entry || entry[1] != REPLAY_CHECK || entry[2] != sum) differs = 1;
        if (entry && entry[1] == REPLAY_CHECK) ++next;
    }
    if (playing) sent = count;
    message[1] = *number = count - sent;
    message[2] = (u32)differs;
    message[3] = step;
    message[4] = sent;
    *out = entries[sent];
    sent = count;
    return message;
}

void pe32_replay_loaded(void)
{
    sent = 0;
}
