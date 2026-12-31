/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "shadow_volume.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(what) do { if (!(what)) { \
    printf("%s:%d: %s\n", __FILE__, __LINE__, #what); ++failures; } } while (0)

static const float UPRIGHT[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}, ORIGIN[3] = {0};

static bool same(Vec3 a, Vec3 b)
{
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

/* Whether each edge is run along as often in one way as in the other. */
static bool closed(const struct shadow_volume *v)
{
    for (int i = 0; i < v->count; ++i) {
        const Vec3 a = v->verts[i], b = v->verts[i - i % 3 + (i + 1) % 3];
        int sum = 0;
        for (int k = 0; k < v->count; ++k) {
            const Vec3 c = v->verts[k], d = v->verts[k - k % 3 + (k + 1) % 3];
            sum += (same(a, c) && same(b, d)) - (same(a, d) && same(b, c));
        }
        if (sum) return false;
    }
    return true;
}

/* How many prisms P is in: what a ray from there leaves, less what it enters. */
static int layers(const struct shadow_volume *v, Vec3 p)
{
    const Vec3 d = {0.36f, 0.48f, 0.8f};
    int count = 0;
    for (int i = 0; i < v->count; i += 3) {
        const Vec3 *t = v->verts + i;
        const double ux = t[1].x - t[0].x, uy = t[1].y - t[0].y, uz = t[1].z - t[0].z;
        const double wx = t[2].x - t[0].x, wy = t[2].y - t[0].y, wz = t[2].z - t[0].z;
        const double nx = uy * wz - uz * wy, ny = uz * wx - ux * wz, nz = ux * wy - uy * wx;
        const double along = nx * d.x + ny * d.y + nz * d.z;
        if (along == 0) continue;
        const double px = p.x - t[0].x, py = p.y - t[0].y, pz = p.z - t[0].z;
        const double far = -(nx * px + ny * py + nz * pz) / along;
        const double qx = py * d.z - pz * d.y, qy = pz * d.x - px * d.z, qz = px * d.y - py * d.x;
        const double a = -(wx * qx + wy * qy + wz * qz) / along, b = (ux * qx + uy * qy + uz * qz) / along;
        if (far > 0 && a > 0 && b > 0 && a + b < 1) count += along > 0 ? 1 : -1;
    }
    return count;
}

static void add_quad(Vec3 *out, int *n, Vec3 a, Vec3 b, Vec3 c, Vec3 d)
{
    const Vec3 all[6] = {a, b, c, a, c, d};
    memcpy(out + 3 * *n, all, sizeof all);
    *n += 2;
}

/* A closed box from -10 to 10. */
static int make_box(Vec3 *out)
{
    int n = 0;
    Vec3 p[8];
    for (int i = 0; i < 8; ++i) p[i] = (Vec3){i & 1 ? 10 : -10, i & 2 ? 10 : -10, i & 4 ? 10 : -10};
    add_quad(out, &n, p[0], p[1], p[3], p[2]);
    add_quad(out, &n, p[4], p[6], p[7], p[5]);
    add_quad(out, &n, p[0], p[4], p[5], p[1]);
    add_quad(out, &n, p[2], p[3], p[7], p[6]);
    add_quad(out, &n, p[0], p[2], p[6], p[4]);
    add_quad(out, &n, p[1], p[5], p[7], p[3]);
    return n;
}

static void test_box(void)
{
    Vec3 corners[36];
    struct shadow_mesh m = {0};
    struct shadow_volume v = {0};
    CHECK(shadow_mesh_make(&m, corners, make_box(corners)));
    CHECK(m.npoints == 8 && m.ntris == 12 && m.nedges == 18);
    const float place[3] = {5, 100, 0};
    CHECK(shadow_volume_add(&v, &m, UPRIGHT, place, (Vec3){0.6f, 0.8f, 0}, 0, -10));
    CHECK(closed(&v));
    /* 24 caps and only the walls of the outline, of both halves of the box. */
    CHECK(v.count < 3 * (24 + 2 * 14));
    /* On the ground it is 75 to the left. */
    CHECK(layers(&v, (Vec3){-70, 0.5f, 1}) == 2);
    CHECK(layers(&v, (Vec3){5, 0.5f, 1}) == 0);
    CHECK(layers(&v, (Vec3){-70, 0.5f, 12}) == 0);
    CHECK(layers(&v, (Vec3){5, 130, 1}) == 0);
    CHECK(layers(&v, (Vec3){-85, -11, 1}) == 0);
    /* Turned by 45 degrees it is wider. */
    const float s = 0.70711f, turned[9] = {s, 0, s, 0, 1, 0, -s, 0, s};
    v.count = 0;
    CHECK(shadow_volume_add(&v, &m, turned, place, (Vec3){0.6f, 0.8f, 0}, 0, -10));
    CHECK(closed(&v));
    CHECK(layers(&v, (Vec3){-70, 0.5f, 12.2f}) > 0);
    shadow_mesh_free(&m);
    shadow_volume_free(&v);
}

/* As the game's meshes are: open, with sides to either way and fins on an edge. */
static void test_soup(void)
{
    enum { COUNT = 40 };
    static Vec3 corners[3 * COUNT];
    struct shadow_mesh m = {0};
    struct shadow_volume v = {0};
    srand(7);
    for (int i = 0; i < 3 * COUNT; ++i) {
        /* From few points, so that many share an edge or have no area. */
        const int k = rand() % 12;
        corners[i] = (Vec3){(float)(k * 37 % 11), (float)(k * 5 % 7), (float)(k * 3 % 13)};
    }
    CHECK(shadow_mesh_make(&m, corners, COUNT));
    CHECK(m.npoints <= 12);
    for (int i = 0; i < 50; ++i) {
        const Vec3 sun = {cosf((float)i) * 0.8f, 0.6f, sinf((float)i) * 0.8f};
        v.count = 0;
        CHECK(shadow_volume_add(&v, &m, UPRIGHT, ORIGIN, sun, 0.5f, -5));
        CHECK(v.count <= 24 * m.ntris);
        CHECK(closed(&v));
        /* Right behind each triangle there is shade, whichever way it faces. */
        for (int t = 0; t < m.ntris; ++t) {
            Vec3 p = {0, 0, 0};
            for (int k = 0; k < 3; ++k) {
                const Vec3 q = m.points[m.corners[t][k]];
                const float part[3] = {0.31f, 0.33f, 0.36f};
                p = (Vec3){p.x + q.x * part[k], p.y + q.y * part[k], p.z + q.z * part[k]};
            }
            p = (Vec3){p.x - sun.x, p.y - sun.y, p.z - sun.z};
            const Vec3 a = m.points[m.corners[t][0]], b = m.points[m.corners[t][1]], c = m.points[m.corners[t][2]];
            const Vec3 u = {b.x - a.x, b.y - a.y, b.z - a.z}, w = {c.x - a.x, c.y - a.y, c.z - a.z};
            const float facing = (u.y * w.z - u.z * w.y) * sun.x + (u.z * w.x - u.x * w.z) * sun.y +
                                 (u.x * w.y - u.y * w.x) * sun.z;
            if (fabsf(facing) > 1) CHECK(layers(&v, p) > 0);
        }
    }
    shadow_mesh_free(&m);
    CHECK(shadow_mesh_make(&m, corners, 0) && !m.ntris);
    shadow_volume_free(&v);
}

int main(void)
{
    test_box();
    test_soup();
    return failures != 0;
}
