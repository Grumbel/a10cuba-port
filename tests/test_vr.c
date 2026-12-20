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
    CHECK(sizeof(struct vr_eye) == 28);
    CHECK(!vr_claim(&box));
    box.state = VR_REQUEST;
    CHECK(vr_claim(&box) && !vr_claim(&box));
    box.state = VR_READY;
    CHECK(!vr_claim(&box));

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
        CHECK(eyes[i].focal % 4 == 0 && eyes[i].focal > 200);
        CHECK(eyes[i].focal * tanf(1.05f) < VR_SIZE/2);
    }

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
