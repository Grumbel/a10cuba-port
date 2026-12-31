/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "pe32_arena.h"

#include "arenas.h"

/* The function at 0x41c0a0 turns a list row into a mission number and loads
 * the databases for it. For a network game 0x414450 does the same with the
 * number of the arena + 14 and other databases. These are the constants to
 * exchange, as offsets into the image; docs/arenas.md has the details. */
enum {
    MISSION = 0x1c137,          /* mission number of row 4 (Airstrike) */
    MODELS = 0x1c28b,           /* string ids of the databases */
    TERRAIN = 0x1c2dc,
    PLAYER_DIGIT = 0x174e0,     /* first digit of a player's name */
    PLAYER_ID = 0x17510         /* number of the player at this computer */
};

enum { CUBA_MODELS = 0x138b, CUBA_TERRAIN = 0x138c, NET_MODELS = 0x138d, NET_TERRAIN = 0x138e };

static pe32_u8 *exe;

static pe32_u32 get32(const pe32_u8 *p)
{
    return p[0] | (pe32_u32)p[1] << 8 | (pe32_u32)p[2] << 16 | (pe32_u32)p[3] << 24;
}

static void put32(pe32_u8 *p, pe32_u32 value)
{
    int i;
    for (i = 0; i < 4; ++i) p[i] = (pe32_u8)(value >> 8 * i);
}

int pe32_arena_install(pe32_u8 *image, pe32_u32 size)
{
    /* mov ecx,[esp+4]; sub esp,4 and mov ecx,ds:0x45d410; xor eax,eax */
    static const pe32_u8 digit[] = {0x8b, 0x4c, 0x24, 0x04, 0x83, 0xec, 0x04};
    static const pe32_u8 id[] = {0x8b, 0x0d, 0x10, 0xd4, 0x45, 0x00, 0x33, 0xc0};
    static const pe32_u8 one[] = {0xb8, 1, 0, 0, 0, 0xc3};      /* mov eax,1; ret */
    pe32_u32 i;
    exe = 0;
    if (size < TERRAIN + 4 || get32(image + MISSION) != 0 ||
        get32(image + MODELS) != CUBA_MODELS || get32(image + TERRAIN) != CUBA_TERRAIN) {
        return -1;
    }
    for (i = 0; i < sizeof digit; ++i) {
        if (image[PLAYER_DIGIT + i] != digit[i]) return -1;
    }
    for (i = 0; i < sizeof id; ++i) {
        if (image[PLAYER_ID + i] != id[i]) return -1;
    }
    /* The arenas ask for the player when they put the aircraft into the
     * world. There is no list of players without a session: always answer 1. */
    for (i = 0; i < sizeof one; ++i) image[PLAYER_DIGIT + i] = image[PLAYER_ID + i] = one[i];
    exe = image;
    return 0;
}

int pe32_arena_select(int index)
{
    int arena = arena_of(index);
    if (!exe) return index;
    put32(exe + MISSION, arena < 0 ? 0 : (pe32_u32)(ARENA_GROUP + arena));
    put32(exe + MODELS, arena < 0 ? CUBA_MODELS : NET_MODELS);
    put32(exe + TERRAIN, arena < 0 ? CUBA_TERRAIN : NET_TERRAIN);
    return arena < 0 ? index : ARENA_ROW;
}
