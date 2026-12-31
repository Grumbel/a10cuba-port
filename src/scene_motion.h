/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_SCENE_MOTION_H
#define A10_SCENE_MOTION_H

#include <math.h>
#include <string.h>

/* The simulator takes 20 steps in a second. In between the host moves things
 * from the last step but one to the last one. */

/* When the last step came, in milliseconds. The steps arrive unevenly, so this
 * follows them only slowly. Zero is a clock before its first step. */
struct scene_clock {
    double last, step, period;
};

static inline void scene_clock_step(struct scene_clock *c, double now)
{
    double since = now - c->last;
    if (c->period <= 0) c->period = 50;
    c->last = now;
    /* After a pause, or if frames are missing, start again. */
    if (since < 5 || since > 4 * c->period) {
        c->step = now;
        return;
    }
    c->period += 0.05 * (since - c->period);
    double late = now - (c->step + c->period);
    c->step = fabs(late) > 0.8 * c->period ? now : c->step + c->period + 0.1 * late;
}

/* How far to go: 0 is the last step but one, 1 the last one. A little more or
 * less keeps the pace if a step is late or early. */
static inline float scene_clock_at(const struct scene_clock *c, double now)
{
    if (c->period <= 0) return 1;
    return (float)fmin(1.25, fmax(-0.25, (now - c->step) / c->period));
}

/* Whether three axes turned so far that it must be a jump. */
static inline int scene_turned_far(const float a[9], const float b[9], float least)
{
    for (int i = 0; i < 9; i += 3)
        if (a[i] * b[i] + a[i + 1] * b[i + 1] + a[i + 2] * b[i + 2] < least) return 1;
    return 0;
}

static inline void scene_mix_axes(const float a[9], const float b[9], float t, float out[9])
{
    for (int i = 0; i < 9; i += 3) {
        float sum = 0;
        for (int k = i; k < i + 3; ++k) {
            out[k] = a[k] + t * (b[k] - a[k]);
            sum += out[k] * out[k];
        }
        /* Some axes are missing in the game, such as those of flat shadows. */
        if (sum < 0.25f) memcpy(out + i, b + i, 3 * sizeof *out);
        else for (int k = i; k < i + 3; ++k) out[k] /= sqrtf(sum);
    }
}

#endif
