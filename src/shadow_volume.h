/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_SHADOW_VOLUME_H
#define A10_SHADOW_VOLUME_H

#include "db_mesh.h"

#include <stdbool.h>

/* The space that a mesh keeps the sun from, for a stencil buffer. The game's
 * meshes are not closed, and up to four faces share an edge. So each triangle has a
 * closed prism of its own, whichever side it turns to the sun, and a point is
 * in the shade if it is in any of them. Walls between two prisms cancel out
 * and are left out. */
struct shadow_mesh {
    Vec3 *points;
    int (*corners)[3];          /* points of each triangle */
    int (*sides)[3];            /* its edges from 1, negative if it runs along them backwards */
    int (*edges)[2];
    int npoints, ntris, nedges;
};

struct shadow_volume {
    Vec3 *verts;                /* three for each triangle */
    int count, room;
    Vec3 *ends;                 /* for shadow_volume_add */
    int *sums;
    int nends, nsums;
};

/* From three corners for each triangle. Equal ones become one point. */
bool shadow_mesh_make(struct shadow_mesh *m, const Vec3 *corners, int ntris);
void shadow_mesh_free(struct shadow_mesh *m);

/* Append the volume of a mesh with these axes at PLACE. It begins START behind
 * the mesh and ends at the height BOTTOM. SUN is the direction to the sun, which has
 * to be above the horizon. */
bool shadow_volume_add(struct shadow_volume *v, const struct shadow_mesh *m, const float axes[9],
                       const float place[3], Vec3 sun, float start, float bottom);
void shadow_volume_free(struct shadow_volume *v);

#endif
