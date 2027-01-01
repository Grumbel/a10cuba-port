/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "scene_motion.h"

#undef NDEBUG
#include <assert.h>
#include <stdio.h>

/* A bomb under a turning aircraft. The game rounds both places and the axes. */
static void check_rigid(void)
{
    const float bomb[3] = {190, -26, 16};
    struct scene_rigid rigid = {0};
    float worst_raw = 0, worst = 0;
    for (int step = 0; step < 400; ++step) {
        float a = 0.021f * step, b = 0.5f * sinf(0.013f * step), axes[9], place[3], local[3], same[9];
        float turn[9] = {cosf(a), sinf(a) * cosf(b), sinf(a) * sinf(b),
                         -sinf(a), cosf(a) * cosf(b), cosf(a) * sinf(b), 0, -sinf(b), cosf(b)};
        for (int i = 0; i < 9; ++i) axes[i] = roundf(turn[i] * 16384) / 16384;
        for (int i = 0; i < 3; ++i) {
            place[i] = truncf(axes[i] * bomb[0] + axes[3 + i] * bomb[1] + axes[6 + i] * bomb[2]);
            place[i] += place[i] > 0 ? 0.5f : place[i] < 0 ? -0.5f : 0;
        }
        for (int i = 0; i < 3; ++i)
            local[i] = axes[3 * i] * place[0] + axes[3 * i + 1] * place[1] + axes[3 * i + 2] * place[2];
        scene_axes_in(axes, axes, same);
        scene_rigid_add(&rigid, local, same);
        for (int i = 0; i < 3 && step > 100; ++i) {
            worst_raw = fmaxf(worst_raw, fabsf(local[i] - bomb[i]));
            worst = fmaxf(worst, fabsf(rigid.place[i] - bomb[i]));
        }
    }
    printf("rounding moves it by up to %.2f units, %.2f are left\n", worst_raw, worst);
    assert(worst_raw > 0.4f && worst < 0.1f && rigid.steps == 400);
    for (int i = 0; i < 9; ++i) assert(fabsf(rigid.axes[i] - (i % 4 == 0)) < 1e-3f);
    /* There and back. */
    const float space[9] = {0.8f, 0.6f, 0, -0.6f, 0.8f, 0, 0, 0, 1}, part[9] = {0, 1, 0, -1, 0, 0, 0, 0, 1};
    float in[9], out[9];
    scene_axes_in(space, part, in);
    scene_axes_out(space, in, out);
    for (int i = 0; i < 9; ++i) assert(fabsf(out[i] - part[i]) < 1e-6f);
    /* It really moves. */
    scene_rigid_add(&rigid, (float[3]){190, -40, 16}, rigid.axes);
    assert(rigid.place[1] == -40 && rigid.steps == 1);
}

static void check_ladder(void)
{
    /* A line 100 pixels to the right is below the middle after a roll to the right
     * (y goes down), and moves down by the pitch. */
    const struct scene_ladder level = {200, 100, 0, 0, 800}, rolled = {200, 100, 0.05f, 0.5f, 800};
    const float point[2] = {300, 100};
    float out[2], back[2];
    scene_ladder_move(&level, &rolled, point, out);
    assert(fabsf(out[0] - (200 + 100 * cosf(0.5f) - 40 * sinf(0.5f))) < 1e-3f);
    assert(fabsf(out[1] - (100 + 100 * sinf(0.5f) + 40 * cosf(0.5f))) < 1e-3f);
    scene_ladder_move(&rolled, &level, out, back);
    assert(fabsf(back[0] - 300) < 1e-3f && fabsf(back[1] - 100) < 1e-3f);

    struct scene_ladder half = scene_ladder_at(&level, &rolled, 0.5f);
    assert(fabsf(half.pitch - 0.025f) < 1e-6f && fabsf(half.roll - 0.25f) < 1e-6f);
    /* On its back it takes the short way. */
    const struct scene_ladder left = {200, 100, 0, -3.1f, 800}, right = {200, 100, 0, 3.1f, 800};
    half = scene_ladder_at(&left, &right, 0.5f);
    assert(fabsf(fabsf(half.roll) - 3.14159f) < 1e-3f);
    /* There was none before. */
    half = scene_ladder_at(&(struct scene_ladder){0}, &rolled, 0.5f);
    assert(half.roll == rolled.roll && half.pitch == rolled.pitch);
}

/* A camera behind an aircraft that turns and climbs slowly. Both are in whole units. */
static void check_track(void)
{
    struct scene_track track = {0};
    float raw = 0, smooth = 0, last[3] = {0};
    for (int i = 0; i < 200; ++i) {
        /* Zoom from step 100 to 120. */
        float far = i < 100 ? 500 : i < 120 ? 500 + 20 * (float)(i - 100) : 900;
        float way = 0.06f * (float)i, seen[3] = {roundf(way), roundf(-way * 0.7f), roundf(far)}, fix[3];
        scene_track_add(&track, seen, fix);
        for (int k = 0; k < 3; ++k) assert(fabsf(fix[k]) <= 1);
        float off = seen[0] - way, now = off + fix[0];
        if (i > 50) {
            raw = fmaxf(raw, fabsf(off - last[0]));
            smooth = fmaxf(smooth, fabsf(now - last[1]));
            assert(fabsf(now) < 1);
        }
        last[0] = off;
        last[1] = now;
    }
    printf("an aircraft jumps by %.2f units, %.2f are left\n", raw, smooth);
    assert(raw > 0.9f && smooth < 0.35f);
    /* Another view begins anew. */
    float fix[3];
    scene_track_add(&track, (float[3]){300, 0, 900}, fix);
    assert(fix[0] == 0 && fix[1] == 0);

    const float camera[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    assert(!scene_jumped((float[3]){1, 2, 3}, camera));
    assert(!scene_jumped((float[3]){10, -20, 507}, camera));    /* the end of a zoom */
    assert(scene_jumped((float[3]){10, 45, -2500}, camera));    /* out of the cockpit */
    assert(scene_jumped((float[3]){300, 0, 300}, camera));      /* to something else */
}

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
    check_rigid();
    check_ladder();
    check_track();
    return 0;
}
