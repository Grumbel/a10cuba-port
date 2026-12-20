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

/* Fit the selected eyes side by side at equal height. An unselected eye
 * has zero aspect. Share the split pixel to avoid a gap on odd widths. */
struct vr_mirror_layout {
    int left, split, right, bottom, top;
};

static inline struct vr_mirror_layout vr_fit_mirror(int w, int h, float left, float right)
{
    float aspect = left + right;
    if (w <= 0 || h <= 0 || aspect <= 0) return (struct vr_mirror_layout){0};
    float height = fminf(h, w / aspect);
    int width = lroundf(height * aspect);
    int x = (w - width) / 2, y = (h - (int)lroundf(height)) / 2;
    return (struct vr_mirror_layout){x, x + lroundf(height * left), x + width,
                                     y, y + lroundf(height)};
}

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
}

/* Match the requested pixel density along both axes. The DLL has a single
 * focal length in multiples of four and supports an off-centre view rect.
 * Leave a 5% border on each side for late rotation. Reduce density evenly
 * if either extent would exceed the span buffer, preserving the whole FOV. */
static inline int vr_projection(XrFovf fov, int w, int h, struct vr_eye *eye)
{
    float l = tanf(fov.angleLeft), r = tanf(fov.angleRight);
    float d = tanf(fov.angleDown), u = tanf(fov.angleUp);
    float x = r - l, y = u - d;
    if (w <= 0 || h <= 0 || !(l <= 0 && r >= 0 && d <= 0 && u >= 0) ||
        !(x > 0 && y > 0) || !isfinite(x) || !isfinite(y)) return 0;
    float density = fmaxf(w / x, h / y);
    float limit = VR_MAX_SIZE / (1.1f * fmaxf(x, y));
    int focal = 4 * (int)fminf(8191, fminf(ceilf(density / 4), floorf(limit / 4)));
    if (focal < 4) return 0;
    eye->focal = focal;
    eye->width = 8 * (int)ceilf(1.1f * x * focal / 8);
    eye->height = 8 * (int)ceilf(1.1f * y * focal / 8);
    eye->center_x = (int)lroundf((eye->width - (l + r) * focal) / 2);
    eye->center_y = (int)lroundf((eye->height + (d + u) * focal) / 2);
    return vr_valid_eye(eye);
}
#endif
