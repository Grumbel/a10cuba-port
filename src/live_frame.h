/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_LIVE_FRAME_H
#define A10_LIVE_FRAME_H

/* An extended frame carries the palette and indexed overlay picture
 * (a uniform backdrop replaces the software world),
 * followed by two 32-bit words (stream length in words and glass tint
 * mask), the polygon stream and a layer byte per pixel.
 * The stream starts with three projection words: signed (left, top)
 * and (fx, fy) pairs, x low, and the positive near distance. The focal
 * lengths are in quarter pixels at the near plane.
 * Screen polygons have {priority:16, palette:8, count:8} followed by
 * signed quarter-pixel pairs (x low, y high). Camera polygons have a
 * zero marker, the same header and signed 32-bit x,y,z triples.
 * No guest addresses or ABI-dependent types cross the pipe. */
#define A10_LIVE_FRAME 0xa10f0005u
enum { LIVE_WORDS = 262144, LIVE_CORNERS = 150, LIVE_PROJECTION = 3 };
enum { LIVE_WORLD, LIVE_PANEL, LIVE_GLASS, LIVE_OVERLAY };

#endif
