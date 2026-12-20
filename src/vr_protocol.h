/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_VR_PROTOCOL_H
#define A10_VR_PROTOCOL_H

/* Shared by the SDL host and the i386 renderer. Either can claim a
 * pending REQUEST. The host can refresh it with a newer pose until
 * the runner claims it and publishes both views together as READY. */
enum { VR_IDLE, VR_REQUEST, VR_BUSY, VR_READY };
enum { VR_CLEAR, VR_PANEL, VR_GLASS, VR_OVERLAY };
enum { VR_SIZE = 864, VR_WIDTH = 640, VR_HEIGHT = 480 };

struct vr_eye {
    short axes[9];       /* eye axes in seat space, Q14, right/up/forward */
    short offset[3];     /* seat-space translation, Q8 camera units */
    int focal;           /* pixels, positive multiple of four */
};

struct vr_mailbox {
    unsigned state;
    struct vr_eye eyes[2];
    unsigned char world[2][VR_SIZE * VR_SIZE];
    unsigned char palette[1024];
    unsigned char panel[VR_WIDTH * VR_HEIGHT];
    unsigned char mask[VR_WIDTH * VR_HEIGHT];
    int panel_top, panel_focal;
};

static inline int vr_claim(struct vr_mailbox *box)
{
    unsigned expected = VR_REQUEST;
    return __atomic_compare_exchange_n(&box->state, &expected, VR_BUSY,
                                       0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

static inline int vr_round(int value, int scale)
{
    return (value + (value < 0 ? -scale / 2 : scale / 2)) / scale;
}

/* Compose the two world-to-camera bases. Keep the fractional translation
 * through the dot product so small IPDs survive diagonal headings. */
static inline void vr_transform(const struct vr_eye *eye, const short base[9],
                                short axes[9], int delta[3])
{
    for (int col = 0; col < 3; ++col) {
        int position = 0;
        for (int i = 0; i < 3; ++i)
            position += eye->offset[i] * base[i * 3 + col];
        delta[col] = vr_round(position, 16384 * 256);
        for (int row = 0; row < 3; ++row) {
            int sum = 0;
            for (int i = 0; i < 3; ++i)
                sum += eye->axes[row * 3 + i] * base[i * 3 + col];
            axes[row * 3 + col] = (short)vr_round(sum, 16384);
        }
    }
}
#endif
