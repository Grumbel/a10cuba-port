/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_LIVE_FRAME_H
#define A10_LIVE_FRAME_H

/* An extended frame carries the palette and indexed overlay picture
 * (a uniform backdrop replaces the software world),
 * followed by two 32-bit words (stream length in words and glass tint
 * mask), the polygon stream and a layer byte per pixel.
 * The stream starts with three projection words: signed (left, top)
 * and (fx, fy) pairs, x low, then the positive near distance (low 16)
 * and 256 minus the scenario light level (high 16, zero in daylight).
 * The focal lengths are in quarter pixels at the near plane.
 * Screen polygons have {priority:16, palette:8, count:8} followed by
 * signed quarter-pixel pairs (x low, y high). The reserved count
 * LIVE_SKY denotes a full-viewport background with no pairs.
 * Camera polygons have a marker {exponent:16, zero:16}, the same
 * header and signed 32-bit x,y,z triples. Multiply by 2^exponent
 * (signed) for world distances.
 * The ground backdrop uses LIVE_GROUND instead of the zero marker.
 * Its header is followed by the camera altitude and the world up
 * vector in eye space (Q14 x,y packed low first, then z in low 16).
 * Projection and near clipping use the original triples.
 * No guest addresses or ABI-dependent types cross the pipe. */
#define A10_LIVE_FRAME 0xa10f0005u
/* After a scene (scene_frame.h) the stream has only its projection. If nothing
 * of the picture would be seen over that, this one comes in place of the other,
 * without the picture and the layers. */
#define A10_BARE_FRAME 0xa10f000cu
enum { LIVE_SKY = 1, LIVE_GROUND = 0x100, LIVE_GROUND_WORDS = 3 };
enum { LIVE_WORDS = 262144, LIVE_CORNERS = 150, LIVE_PROJECTION = 3 };
enum { LIVE_WORLD, LIVE_PANEL, LIVE_GLASS, LIVE_OVERLAY };

#endif
