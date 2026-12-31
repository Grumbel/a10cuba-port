/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "scene_motion.h"

#undef NDEBUG
#include <assert.h>
#include <stdio.h>

int main(void)
{
    struct scene_clock clock = {0};
    assert(scene_clock_at(&clock, 1000) == 1);      /* nothing to mix yet */

    /* Steps every 50 ms that arrive up to 8 ms late, 90 pictures a second:
     * a thing at even speed has to move evenly. */
    double next = 1000, shown = 0, slowest = 1e9, fastest = 0;
    int step = 0, pictures = 0;
    for (double now = 1000; now < 6000; now += 1000 / 90.0) {
        double late = step * 5 % 9;
        while (now >= next + late) {
            scene_clock_step(&clock, now);
            ++step;
            next += 50;
            late = step * 5 % 9;
        }
        double at = step - 1 + scene_clock_at(&clock, now), moved = at - shown;
        if (++pictures > 180) {
            slowest = fmin(slowest, moved);
            fastest = fmax(fastest, moved);
        }
        shown = at;
    }
    double even = 1000 / 90.0 / 50;
    printf("%.3f to %.3f steps for each picture, %.3f is even\n", slowest, fastest, even);
    assert(slowest > 0.8 * even && fastest < 1.2 * even);

    /* A pause does not make up for lost steps, and nothing runs away. */
    assert(scene_clock_at(&clock, 60000) == 1.25f);
    scene_clock_step(&clock, 60000);
    assert(scene_clock_at(&clock, 60000) == 0);
    assert(fabs(scene_clock_at(&clock, 60025) - 0.5) < 0.05);

    const float upright[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    const float turned[9] = {0.8f, 0.6f, 0, -0.6f, 0.8f, 0, 0, 0, 1};
    const float flat[9] = {1, 0, 0, 0, 0, 0, 0, 0, 1};
    float mixed[9];
    scene_mix_axes(upright, turned, 0.5f, mixed);
    assert(fabsf(mixed[0] - 0.9487f) < 1e-3f && fabsf(mixed[1] - 0.3162f) < 1e-3f);
    assert(fabsf(mixed[3] + mixed[1]) < 1e-6f && mixed[8] == 1);
    scene_mix_axes(flat, flat, 0.5f, mixed);
    assert(mixed[0] == 1 && mixed[4] == 0);
    assert(!scene_turned_far(upright, turned, 0.5f) && scene_turned_far(upright, turned, 0.9f));
    return 0;
}
