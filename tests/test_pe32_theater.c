/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#undef NDEBUG
#include <assert.h>

#include "pe32_theater.h"

static int verdict(const char *name, struct a10_tally tally)
{
    return a10_scenario_verdict(a10_scenario_find(name), &tally);
}

#define TALLY(...) ((struct a10_tally){__VA_ARGS__})

int main(void)
{
    static const char *const others[] = {
        "", "miss0", "t_cuba1", "germny", "germny8", "germny10", "germnyx",
        "redflg4", "qs2", "q", "WORLD"};
    const struct a10_scenario *s;
    pe32_u8 image[64] = {0};
    unsigned i;

    for (i = 0; i < sizeof others / sizeof *others; ++i) {
        assert(!a10_scenario_find(others[i]));
    }
    s = a10_scenario_find("germny4");
    assert(s && s->theater == A10_GERMANY && s->number == 4);
    assert(s->ground == 3 && s->clouds == 1 && s->haze == 0xb4 && s->knots == 22);
    assert(s->red == 0x3a && s->green == 0x66 && s->blue == 0x1f);
    s = a10_scenario_find("redflg3");
    assert(s && s->ground == 5 && s->time == 0x229b60 && s->wind == 0xeaab);
    s = a10_scenario_find("qs1");
    assert(s && s->ground == 1 && s->blue == 0x52 && s->clouds == 1);

    assert(verdict("germny0", TALLY(.dead[1] = 5)) == 0);
    assert(verdict("germny0", TALLY(.dead[1] = 6)) == 1);
    assert(verdict("germny1", TALLY(.alive[1] = 1)) == 0);
    assert(verdict("germny1", TALLY(.dead[1] = 1)) == 1);
    assert(verdict("germny2", TALLY(.dead[1] = 5)) == 1);
    assert(verdict("germny2", TALLY(.dead[1] = 4, .alive[1] = 1, .taxiing = 1)) == -1);
    assert(verdict("germny3", TALLY(.alive[1] = 1)) == 0);
    assert(verdict("germny3", TALLY(.alive[1] = 1, .stopped = 1)) == -1);
    assert(verdict("germny3", TALLY(.alive[2] = 1)) == 0);
    assert(verdict("germny3", TALLY(.dead[1] = 3, .dead[2] = 2)) == 1);
    assert(verdict("germny4", TALLY(.alive = {0, 1, 2, 3}, .passed = 2)) == 0);
    assert(verdict("germny4", TALLY(.alive = {0, 1, 2, 3}, .passed = 3)) == 1);
    assert(verdict("germny4", TALLY(.alive = {0, 1, 2, 0})) == 1);
    assert(verdict("germny4", TALLY(.alive = {0, 1, 1, 0})) == -1);
    assert(verdict("germny4", TALLY(.alive = {0, 0, 2, 0})) == -1);
    assert(verdict("germny5", TALLY(.alive[1] = 1, .landed = 1)) == 0);
    assert(verdict("germny5", TALLY(.dead[1] = 9)) == 0);
    assert(verdict("germny5", TALLY(.dead[1] = 9, .landed = 1)) == 1);
    assert(verdict("germny6", TALLY(.alive[1] = 5, .stopped = 1)) == 0);
    assert(verdict("germny6", TALLY(.alive[1] = 2, .stopped = 2)) == 1);
    assert(verdict("germny6", TALLY(.dead[1] = 5)) == -1);
    assert(verdict("germny7", TALLY(.alive[1] = 2, .buildings = 1)) == 1);
    assert(verdict("germny7", TALLY(.alive[1] = 3, .buildings = 1)) == 0);
    assert(verdict("germny7", TALLY(.alive[2] = 1, .buildings = 1)) == 0);
    assert(verdict("germny7", TALLY(.dead[1] = 4)) == -1);
    assert(verdict("redflg0", TALLY(.dead = {0, 1, 1, 1, 1, 0})) == 0);
    assert(verdict("redflg0", TALLY(.dead = {0, 1, 1, 1, 1, 1})) == 1);
    assert(verdict("redflg1", TALLY(.alive[1] = 1)) == 0);
    assert(verdict("redflg1", TALLY(.alive[1] = 1, .climbed = 1)) == 1);
    assert(verdict("redflg3", TALLY(.dead = {0, 1, 0})) == 0);
    assert(verdict("redflg3", TALLY(.dead = {0, 1, 1})) == 1);
    assert(verdict("qs0", TALLY(.dead[1] = 20)) == 0);

    assert(pe32_theater_install(image, sizeof image) == -1);
    return 0;
}
