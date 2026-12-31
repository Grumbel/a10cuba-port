/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#undef NDEBUG
#include <assert.h>
#include <string.h>

#include "arenas.h"
#include "pe32_arena.h"

static pe32_u8 image[0x20000];

int main(void)
{
    static const pe32_u8 digit[] = {0x8b, 0x4c, 0x24, 0x04, 0x83, 0xec, 0x04};
    static const pe32_u8 id[] = {0x8b, 0x0d, 0x10, 0xd4, 0x45, 0x00, 0x33, 0xc0};

    assert(arena_of(15) == -1 && arena_of(16) == 0 && arena_of(19) == 3 && arena_of(20) == -1);

    /* Another program is left alone, and its rows are its own. */
    assert(pe32_arena_install(image, 64) == -1);
    assert(pe32_arena_install(image, sizeof image) == -1);
    assert(pe32_arena_select(17) == 17 && image[0x1c137] == 0);

    image[0x1c28b] = 0x8b;
    image[0x1c28c] = 0x13;
    image[0x1c2dc] = 0x8c;
    image[0x1c2dd] = 0x13;
    memcpy(image + 0x174e0, digit, sizeof digit);
    assert(pe32_arena_install(image, sizeof image) == -1);
    assert(image[0x174e0] == 0x8b);
    memcpy(image + 0x17510, id, sizeof id);
    assert(pe32_arena_install(image, sizeof image) == 0);
    assert(image[0x174e0] == 0xb8 && image[0x17510] == 0xb8);

    assert(pe32_arena_select(19) == 4);     /* Space Hogs, net17 */
    assert(image[0x1c137] == 17 && image[0x1c28b] == 0x8d && image[0x1c2dc] == 0x8e);
    /* A mission chosen after it gets its own files again. */
    assert(pe32_arena_select(4) == 4);
    assert(image[0x1c137] == 0 && image[0x1c28b] == 0x8b && image[0x1c2dc] == 0x8c);
    return 0;
}
