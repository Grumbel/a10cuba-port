/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "vr_math.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); return 1; } } while (0)

int main(void)
{
    static struct vr_mailbox box;
    CHECK(sizeof(struct vr_eye) == 44);
    CHECK(!vr_claim(&box));
    box.state = VR_REQUEST;
    CHECK(vr_claim(&box) && !vr_claim(&box));
    box.state = VR_READY;
    CHECK(!vr_claim(&box));

    struct vr_mirror_layout fit = vr_fit_mirror(960, 640, 1, 0);
    CHECK(fit.left == 160 && fit.split == 800 && fit.right == 800);
    CHECK(fit.bottom == 0 && fit.top == 640);
    fit = vr_fit_mirror(960, 640, 0, 1);
    CHECK(fit.left == 160 && fit.split == 160 && fit.right == 800);
    fit = vr_fit_mirror(960, 640, 1, 1);
    CHECK(fit.left == 0 && fit.split == 480 && fit.right == 960);
    CHECK(fit.bottom == 80 && fit.top == 560);
    fit = vr_fit_mirror(1001, 480, .75f, 1);
    CHECK(fit.left == 80 && fit.split == 440 && fit.right == 920);

    const short identity[] = {16384,0,0, 0,16384,0, 0,0,16384};
    const short right[] = {0,0,-16384, 0,16384,0, 16384,0,0};
    struct vr_seat seat = {0};
    XrView views[2] = {0};
    struct vr_eye eyes[2];
    for (int i = 0; i < 2; ++i) {
        views[i].pose.orientation.w = 1;
        views[i].pose.position.x = i ? .032f : -.032f;
        views[i].fov = (XrFovf){-.8f, .9f, .75f, -1.05f};
        vr_camera(&seat, &views[i], &eyes[i]);
        CHECK(!memcmp(eyes[i].axes, identity, sizeof identity));
        CHECK(eyes[i].offset[0] == (i ? 269 : -269));
        CHECK(vr_projection(views[i].fov, 2160, 2456, &eyes[i]));
        const struct vr_eye *e = &eyes[i];
        CHECK(e->width >= 2160 && e->height >= 2456);
        CHECK(e->center_x < e->width / 2 && e->center_y < e->height / 2);
        CHECK(e->focal * tanf(.8f) < e->center_x);
        CHECK(e->focal * tanf(.9f) < e->width - e->center_x);
        CHECK(e->focal * tanf(.75f) < e->center_y);
        CHECK(e->focal * tanf(1.05f) < e->height - e->center_y);
    }

    /* A resize changes density without changing the pose or clipping FOV. */
    XrFovf square = {-.78539816f, .78539816f, .78539816f, -.78539816f};
    struct vr_eye *eye = &eyes[0];
    CHECK(vr_projection(square, 2160, 2160, eye));
    CHECK(eye->width == 2376 && eye->height == 2376 && eye->focal == 1080);
    CHECK(eye->center_x == 1188 && eye->center_y == 1188);
    CHECK(vr_projection(square, 8192, 8192, eye));
    CHECK(eye->width == VR_MAX_SIZE && eye->height == VR_MAX_SIZE);
    CHECK(eye->focal > 1080 && eye->focal * 2 < eye->width);
    CHECK(vr_projection(square, 864, 864, eye));
    CHECK(eye->focal == 432 && eye->width == 952);
    CHECK(!memcmp(eye->axes, identity, sizeof identity) && eye->offset[0] == -269);
    CHECK(!vr_projection(square, 0, 864, eye));
    CHECK(!vr_projection((XrFovf){0}, 864, 864, eye));
    square.angleLeft = NAN;
    CHECK(!vr_projection(square, 864, 864, eye));
    struct vr_eye bad = *eye;
    bad.height = VR_MAX_SIZE + 8;
    CHECK(!vr_valid_eye(&bad));
    bad = *eye;
    bad.center_x = bad.width + 1;
    CHECK(!vr_valid_eye(&bad));

    short axes[9];
    int delta[3];
    vr_transform(&eyes[0], right, axes, delta);
    CHECK(!memcmp(axes, right, sizeof right));
    CHECK(delta[0] == 0 && delta[1] == 0 && delta[2] == 1);

    /* A seated user facing +X. The two eyes now lie along OpenXR Z. */
    const float h = sqrtf(.5f);
    for (int i = 0; i < 2; ++i) {
        views[i].pose.orientation = (XrQuaternionf){0, -h, 0, h};
        views[i].pose.position = (XrVector3f){1, 1.5f, i ? .032f : -.032f};
    }
    vr_camera(&seat, &views[0], &eyes[0]);
    CHECK(!memcmp(eyes[0].axes, right, sizeof right));
    /* Keep the runtime's translation and heading until a manual recenter. */
    vr_transform(&eyes[0], identity, axes, delta);
    CHECK(delta[0] == 33 && delta[1] == 49 && delta[2] == 1);
    vr_center(&seat, views);
    vr_camera(&seat, &views[0], &eyes[0]);
    CHECK(!memcmp(eyes[0].axes, identity, sizeof identity));
    CHECK(eyes[0].offset[0] == -269 && eyes[0].offset[1] == 0 && eyes[0].offset[2] == 0);
    views[1].pose.position.x += .3048f;
    views[1].pose.position.y += .1524f;
    vr_camera(&seat, &views[1], &eyes[1]);
    vr_transform(&eyes[1], identity, axes, delta);
    CHECK(delta[0] == 1 && delta[1] == 5 && delta[2] == 10);

    seat = (struct vr_seat){0};
    views[0].pose.orientation = (XrQuaternionf){h, 0, 0, h};
    vr_camera(&seat, &views[0], &eyes[0]);
    CHECK(eyes[0].axes[7] == 16384 && eyes[0].axes[5] == -16384);
    views[0].pose.orientation = (XrQuaternionf){0, 0, -h, h};
    vr_camera(&seat, &views[0], &eyes[0]);
    CHECK(eyes[0].axes[1] == -16384 && eyes[0].axes[3] == 16384);
    return 0;
}
