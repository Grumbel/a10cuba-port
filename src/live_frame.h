/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_LIVE_FRAME_H
#define A10_LIVE_FRAME_H

/* An extended frame carries the regular palette and indexed picture,
 * followed by two 32-bit words (stream length in words and glass tint
 * mask), the polygon stream and a layer byte per pixel.
 * Each polygon starts with {priority:16, palette:8, count:8},
 * then count pairs of signed quarter-pixel coordinates, x low, y high.
 * No guest addresses or ABI-dependent types cross the pipe. */
#define A10_LIVE_FRAME 0xa10f0004u
enum { LIVE_WORDS = 262144, LIVE_CORNERS = 150 };
enum { LIVE_WORLD, LIVE_PANEL, LIVE_GLASS, LIVE_OVERLAY };

#endif
