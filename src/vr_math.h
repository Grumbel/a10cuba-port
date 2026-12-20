/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_VR_MATH_H
#define A10_VR_MATH_H

#include <math.h>
#include <openxr/openxr.h>
#include "vr_protocol.h"

struct vr_seat {
    XrVector3f origin;
    float yaw;
};

static inline void vr_center(struct vr_seat *seat, const XrView views[2])
{
    XrVector3f a = views[0].pose.position, b = views[1].pose.position;
    seat->origin = (XrVector3f){(a.x+b.x)/2, (a.y+b.y)/2, (a.z+b.z)/2};
    float x = 0, z = 0;
    for (int i = 0; i < 2; ++i) {
        XrQuaternionf q = views[i].pose.orientation;
        x -= 2 * (q.x*q.z + q.w*q.y);
        z += 1 - 2 * (q.x*q.x + q.y*q.y);
    }
    seat->yaw = atan2f(x, z);
}

/* OpenXR has -Z forward. Reflect both the reference and eye bases, then
 * undo the seated yaw. Preserve pitch and roll relative to gravity. */
static inline void vr_camera(const struct vr_seat *seat, const XrView *view,
                             struct vr_eye *eye)
{
    XrQuaternionf q = view->pose.orientation;
    XrVector3f p = view->pose.position;
    float c = cosf(seat->yaw), s = sinf(seat->yaw);
    float vectors[4][3] = {
        {1-2*(q.y*q.y+q.z*q.z), 2*(q.x*q.y+q.w*q.z), -2*(q.x*q.z-q.w*q.y)},
        {2*(q.x*q.y-q.w*q.z), 1-2*(q.x*q.x+q.z*q.z), -2*(q.y*q.z+q.w*q.x)},
        {-2*(q.x*q.z+q.w*q.y), -2*(q.y*q.z-q.w*q.x), 1-2*(q.x*q.x+q.y*q.y)},
        {p.x-seat->origin.x, p.y-seat->origin.y, seat->origin.z-p.z}
    };
    for (int i = 0; i < 4; ++i) {
        float x = vectors[i][0], z = vectors[i][2];
        vectors[i][0] = c*x - s*z;
        vectors[i][2] = s*x + c*z;
    }
    for (int i = 0; i < 9; ++i)
        eye->axes[i] = (short)lroundf(vectors[i/3][i%3] * 16384);
    /* Training mission altitudes indicate ten camera units per foot. */
    for (int i = 0; i < 3; ++i) {
        float metres = fminf(3, fmaxf(-3, vectors[3][i]));
        eye->offset[i] = (short)lroundf(metres * (2560 / 0.3048f));
    }
    /* Leave a margin for rotation between software frames. */
    XrFovf f = view->fov;
    float extent = fmaxf(fmaxf(-tanf(f.angleLeft), tanf(f.angleRight)),
                         fmaxf(tanf(f.angleUp), -tanf(f.angleDown)));
    eye->focal = (int)(VR_SIZE / (2.2f * fmaxf(0.5f, extent))) & ~3;
    if (eye->focal < 4) eye->focal = 4;
}
#endif
