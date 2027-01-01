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

/* Something that does not move in the space of the own aircraft. The game rounds its
 * place to 3 cm in the space of the world, and so differently as the aircraft turns.
 * The mean of many steps is far better than that. */
struct scene_rigid {
    float place[3], axes[9], steps;
};

/* Axes A in the space with the axes SPACE. */
static inline void scene_axes_in(const float space[9], const float a[9], float out[9])
{
    for (int i = 0; i < 9; ++i) {
        const float *to = space + i % 3 * 3, *from = a + i / 3 * 3;
        out[i] = from[0] * to[0] + from[1] * to[1] + from[2] * to[2];
    }
}

/* And back. */
static inline void scene_axes_out(const float space[9], const float a[9], float out[9])
{
    for (int i = 0; i < 9; ++i) {
        const float *from = a + i / 3 * 3;
        out[i] = from[0] * space[i % 3] + from[1] * space[3 + i % 3] + from[2] * space[6 + i % 3];
    }
}

static inline void scene_rigid_add(struct scene_rigid *r, const float place[3], const float axes[9])
{
    float far = 0;
    for (int i = 0; i < 3; ++i) far = fmaxf(far, fabsf(place[i] - r->place[i]));
    /* More than rounding explains: it moves after all. */
    if (far > 2 || scene_turned_far(r->axes, axes, 0.9998f)) r->steps = 0;
    r->steps = fminf(r->steps + 1, 400);
    for (int i = 0; i < 3; ++i) r->place[i] += (place[i] - r->place[i]) / r->steps;
    for (int i = 0; i < 9; ++i) r->axes[i] += (axes[i] - r->axes[i]) / r->steps;
}

/* The pitch ladder of the head-up display goes up and down and rolls around a
 * point, but does not turn with the heading as the world does. */
struct scene_ladder {
    float x, y, pitch, roll;    /* radians */
    float scale;                /* pixels for one of them, 0 without a ladder */
};

static inline struct scene_ladder scene_ladder_at(const struct scene_ladder *a, const struct scene_ladder *b, float t)
{
    struct scene_ladder at = *b;
    float pitch = b->pitch - a->pitch, roll = remainderf(b->roll - a->roll, 6.2831853f);
    /* Another view, or straight up, where the heading turns round. */
    if (a->scale != b->scale || a->x != b->x || a->y != b->y || fabsf(pitch) > 0.3f || fabsf(roll) > 1)
        return at;
    at.pitch = a->pitch + t * pitch;
    at.roll = b->roll + (t - 1) * roll;
    return at;
}

/* Where a point of the ladder FROM is on the ladder TO. */
static inline void scene_ladder_move(const struct scene_ladder *from, const struct scene_ladder *to,
                                     const float point[2], float out[2])
{
    float x = point[0] - from->x, y = point[1] - from->y;
    float c = cosf(from->roll), s = sinf(from->roll);
    float along = c * x + s * y, down = c * y - s * x + (to->pitch - from->pitch) * to->scale;
    c = cosf(to->roll);
    s = sinf(to->roll);
    out[0] = to->x + c * along - s * down;
    out[1] = to->y + s * along + c * down;
}

#endif
