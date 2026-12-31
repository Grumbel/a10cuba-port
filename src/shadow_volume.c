/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "shadow_volume.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static unsigned mix(uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t h = (a * 2654435761u ^ b) * 2246822519u;
    h = (h ^ h >> 15 ^ c) * 3266489917u;
    return h ^ h >> 13;
}

static uint32_t bits(float f)
{
    uint32_t u;
    f += 0.0f;                  /* no negative zero */
    memcpy(&u, &f, sizeof u);
    return u;
}

static int find_point(struct shadow_mesh *m, int *index, unsigned size, Vec3 p)
{
    unsigned at = mix(bits(p.x), bits(p.y), bits(p.z)) & (size - 1);
    for (; index[at]; at = (at + 1) & (size - 1)) {
        const Vec3 *q = &m->points[index[at] - 1];
        if (q->x == p.x && q->y == p.y && q->z == p.z) return index[at] - 1;
    }
    m->points[m->npoints] = p;
    index[at] = ++m->npoints;
    return m->npoints - 1;
}

static int find_edge(struct shadow_mesh *m, int *index, unsigned size, int a, int b)
{
    const int low = a < b ? a : b, high = a < b ? b : a;
    unsigned at = mix((uint32_t)low, (uint32_t)high, 0) & (size - 1);
    while (index[at] && (m->edges[index[at] - 1][0] != low || m->edges[index[at] - 1][1] != high))
        at = (at + 1) & (size - 1);
    if (!index[at]) {
        m->edges[m->nedges][0] = low;
        m->edges[m->nedges][1] = high;
        index[at] = ++m->nedges;
    }
    return a < b ? index[at] : -index[at];
}

void shadow_mesh_free(struct shadow_mesh *m)
{
    free(m->points);
    free(m->corners);
    free(m->sides);
    free(m->edges);
    memset(m, 0, sizeof *m);
}

bool shadow_mesh_make(struct shadow_mesh *m, const Vec3 *corners, int ntris)
{
    shadow_mesh_free(m);
    if (ntris <= 0) return true;
    const size_t n = (size_t)ntris;
    unsigned size = 16;
    while (size < 6 * n) size *= 2;
    int *points = calloc(size, sizeof *points), *edges = calloc(size, sizeof *edges);
    m->points = malloc(3 * n * sizeof *m->points);
    m->corners = malloc(n * sizeof *m->corners);
    m->sides = malloc(n * sizeof *m->sides);
    m->edges = malloc(3 * n * sizeof *m->edges);
    bool ok = points && edges && m->points && m->corners && m->sides && m->edges;
    for (int t = 0; ok && t < ntris; ++t) {
        int c[3];
        for (int k = 0; k < 3; ++k) c[k] = find_point(m, points, size, corners[3 * t + k]);
        if (c[0] == c[1] || c[1] == c[2] || c[2] == c[0]) continue;
        for (int k = 0; k < 3; ++k) {
            m->corners[m->ntris][k] = c[k];
            m->sides[m->ntris][k] = find_edge(m, edges, size, c[k], c[(k + 1) % 3]);
        }
        ++m->ntris;
    }
    free(points);
    free(edges);
    if (!ok) shadow_mesh_free(m);
    return ok;
}

static bool reserve(void **data, int *room, int count, size_t size)
{
    if (count <= *room) return true;
    int want = count + count / 2;
    void *grown = realloc(*data, (size_t)want * size);
    if (!grown) return false;
    *data = grown;
    *room = want;
    return true;
}

static void add_triangle(struct shadow_volume *v, Vec3 a, Vec3 b, Vec3 c)
{
    v->verts[v->count++] = a;
    v->verts[v->count++] = b;
    v->verts[v->count++] = c;
}

bool shadow_volume_add(struct shadow_volume *v, const struct shadow_mesh *m, const float axes[9],
                       const float place[3], Vec3 sun, float start, float bottom)
{
    /* Both ends of each point: near the mesh, and far from it. Each edge has at most
     * as many walls as triangles, and those have three edges. */
    if (!reserve((void **)&v->ends, &v->nends, 2 * m->npoints, sizeof *v->ends) ||
        !reserve((void **)&v->sums, &v->nsums, m->nedges, sizeof *v->sums) ||
        !reserve((void **)&v->verts, &v->room, v->count + 24 * m->ntris, sizeof *v->verts)) return false;
    Vec3 *near = v->ends, *far = v->ends + m->npoints;
    for (int i = 0; i < m->npoints; ++i) {
        const Vec3 p = m->points[i];
        const Vec3 q = {axes[0] * p.x + axes[3] * p.y + axes[6] * p.z + place[0],
                        axes[1] * p.x + axes[4] * p.y + axes[7] * p.z + place[1],
                        axes[2] * p.x + axes[5] * p.y + axes[8] * p.z + place[2]};
        const float way = fmaxf((q.y - bottom) / sun.y, start + 1);
        near[i] = (Vec3){q.x - sun.x * start, q.y - sun.y * start, q.z - sun.z * start};
        far[i] = (Vec3){q.x - sun.x * way, q.y - sun.y * way, q.z - sun.z * way};
    }
    memset(v->sums, 0, (size_t)m->nedges * sizeof *v->sums);
    for (int t = 0; t < m->ntris; ++t) {
        const int *c = m->corners[t];
        const Vec3 a = near[c[0]], b = near[c[1]], d = near[c[2]];
        const Vec3 u = {b.x - a.x, b.y - a.y, b.z - a.z}, w = {d.x - a.x, d.y - a.y, d.z - a.z};
        const float facing = (u.y * w.z - u.z * w.y) * sun.x + (u.z * w.x - u.x * w.z) * sun.y +
                             (u.x * w.y - u.y * w.x) * sun.z;
        /* The front of each prism is to the sun. */
        const int sign = facing < 0 ? -1 : 1, second = sign > 0 ? c[1] : c[2], third = sign > 0 ? c[2] : c[1];
        add_triangle(v, near[c[0]], near[second], near[third]);
        add_triangle(v, far[c[0]], far[third], far[second]);
        for (int k = 0; k < 3; ++k) {
            const int side = m->sides[t][k];
            v->sums[abs(side) - 1] += side > 0 ? sign : -sign;
        }
    }
    for (int e = 0; e < m->nedges; ++e) {
        const int sum = v->sums[e], a = m->edges[e][sum < 0], b = m->edges[e][sum >= 0];
        for (int i = 0; i < abs(sum); ++i) {
            add_triangle(v, near[b], near[a], far[a]);
            add_triangle(v, near[b], far[a], far[b]);
        }
    }
    return true;
}

void shadow_volume_free(struct shadow_volume *v)
{
    free(v->verts);
    free(v->ends);
    free(v->sums);
    memset(v, 0, sizeof *v);
}
