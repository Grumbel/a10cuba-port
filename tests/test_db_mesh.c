/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "db_mesh.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { if (!(cond)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static int near(float a, float b)
{
    float d = a - b;
    if (d < 0) {
        d = -d;
    }
    return d < 0.001f;
}

static void w16(unsigned char *p, int v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
}

static void w32(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

/* Same triangle fixture as tests/test_a10mesh.py. */
static unsigned char *build_tri(size_t *size, int bad, int exponent, int flags,
                                int x0, int y0, int z0, int x1, int y1, int z1,
                                int x2, int y2, int z2)
{
    enum {
        ROOT = 0x14,
        CHILD = 0x34,
        LEAF = 0x58,
        LOD = 0x7C,
        VERTS = 0x98,
        INDICES = 0xB0,
        FACE = 0xB8,
        FOOTER = 0xCA,
        SYMOFF = 0xD6
    };
    const char syms[] = "root\0tri\0mgColor";
    *size = SYMOFF + sizeof syms;
    unsigned char *buf = calloc(1, *size);
    if (!buf) {
        return NULL;
    }
    w32(buf, A10_DB_MAGIC);
    w32(buf + 4, ROOT);
    w16(buf + 8, (int)sizeof syms);
    w32(buf + 10, SYMOFF);
    w16(buf + 14, 2);
    w32(buf + 16, FOOTER);
    buf[ROOT] = 1;
    w16(buf + ROOT + 4, 1);
    w32(buf + ROOT + 8, 1);
    w32(buf + ROOT + 12, CHILD);
    w32(buf + CHILD, 0x40000000u);
    w32(buf + CHILD + 8, 0x40000000u);
    w32(buf + CHILD + 16, 0x40000000u);
    w32(buf + CHILD + 32, LEAF);
    buf[LEAF] = 2;
    w16(buf + LEAF + 2, 5);
    w32(buf + LEAF + 12, 1000);
    w32(buf + LEAF + 20, LOD);
    buf[LOD] = 3;
    w32(buf + LOD + 8, 1000);
    w16(buf + LOD + 0x0c, 3);
    w16(buf + LOD + 0x0e, exponent);
    w32(buf + LOD + 0x10, VERTS);
    w16(buf + LOD + 0x14, 1);
    w16(buf + LOD + 0x16, 1);
    w32(buf + LOD + 0x18, FACE);
    w16(buf + VERTS + 0, x0);
    w16(buf + VERTS + 2, y0);
    w16(buf + VERTS + 4, z0);
    w16(buf + VERTS + 6, x1);
    w16(buf + VERTS + 8, y1);
    w16(buf + VERTS + 10, z1);
    w16(buf + VERTS + 12, x2);
    w16(buf + VERTS + 14, y2);
    w16(buf + VERTS + 16, z2);
    w16(buf + VERTS + 22, 16384);
    w16(buf + INDICES + 2, 1);
    w16(buf + INDICES + 4, bad ? 99 : 2);
    w16(buf + FACE, flags);
    w16(buf + FACE + 2, 1);
    w32(buf + FACE + 4, INDICES);
    w16(buf + FACE + 8, 4);
    buf[FOOTER + 6] = 46;
    buf[FOOTER + 7] = 57;
    buf[FOOTER + 8] = 27;
    w16(buf + FOOTER + 4, 9);
    w16(buf + FOOTER + 10, 9);
    memcpy(buf + SYMOFF, syms, sizeof syms);
    return buf;
}

static void check_triangle(void)
{
    size_t size = 0;
    unsigned char *buf = build_tri(&size, 0, 5, 0x80, 0, 0, 0, 32, 0, 0, 0, 32, 0);
    DbFile db;
    memset(&db, 0, sizeof db);
    Mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    CHECK(buf && db_open_memory(buf, size, &db) == 0);
    if (buf && db.nmeshes == 1) {
        CHECK(strcmp(db.meshes[0].name, "tri") == 0);
        CHECK(db.meshes[0].lod_off[0] != 0);
        CHECK(db.meshes[0].lod_off[1] == 0);
        CHECK(db_find(&db, "tri") == 0);
        CHECK(db_find(&db, "missing") < 0);
        CHECK(db_load(&db, 0, 0, &mesh) == 0);
        CHECK(mesh.nverts == 3);
        CHECK(mesh.ntris == 1);
        CHECK(mesh.tris[0].i0 == 0 && mesh.tris[0].i1 == 1 && mesh.tris[0].i2 == 2);
        CHECK(near(mesh.verts[0].x, 0) && near(mesh.verts[0].y, 0) && near(mesh.verts[0].z, 0));
        CHECK(near(mesh.verts[1].x, 1) && near(mesh.verts[1].y, 0));
        CHECK(near(mesh.verts[2].y, 1) && near(mesh.verts[2].z, 0));
        CHECK(mesh.tris[0].lit);
        CHECK(!mesh.tris[0].two_sided);
        CHECK(near(mesh.tris[0].normal.z, 1) && near(mesh.tris[0].normal.x, 0));
        CHECK(near(mesh.tris[0].color.r, 46 / 255.0f));
        CHECK(near(mesh.tris[0].color.g, 57 / 255.0f));
        CHECK(near(mesh.tris[0].color.b, 27 / 255.0f));
        CHECK(mesh.min_dist == 0 && mesh.max_dist == 1000);
        CHECK(db_load(&db, 0, 1, &mesh) != 0);
        DbFile again;
        CHECK(db_open_memory(buf, size, &again) == 0);
        CHECK(again.nmeshes == 1);
        db_close(&again);
    }
    mesh_free(&mesh);
    db_close(&db);
    free(buf);
}

static void check_bad_index(void)
{
    size_t size = 0;
    unsigned char *buf = build_tri(&size, 1, 5, 0x80, 0, 0, 0, 32, 0, 0, 0, 32, 0);
    DbFile db;
    Mesh mesh;
    memset(&db, 0, sizeof db);
    memset(&mesh, 0, sizeof mesh);
    CHECK(buf && db_open_memory(buf, size, &db) == 0);
    CHECK(db_load(&db, 0, 0, &mesh) != 0);
    mesh_free(&mesh);
    db_close(&db);
    free(buf);
}

static void check_negative_exponent(void)
{
    size_t size = 0;
    unsigned char *buf = build_tri(&size, 0, -3, 0x80, 4, -2, 1, 12, 0, 0, 0, 8, 0);
    DbFile db;
    Mesh mesh;
    memset(&db, 0, sizeof db);
    memset(&mesh, 0, sizeof mesh);
    CHECK(buf && db_open_memory(buf, size, &db) == 0);
    CHECK(db_load(&db, 0, 0, &mesh) == 0);
    CHECK(near(mesh.verts[0].x, 32) && near(mesh.verts[0].y, -16) && near(mesh.verts[0].z, 8));
    CHECK(near(mesh.verts[1].x, 96));
    CHECK(near(mesh.verts[2].y, 64));
    mesh_free(&mesh);
    db_close(&db);
    free(buf);
}

static void check_face_flags(void)
{
    size_t size = 0;
    unsigned char *buf;
    DbFile db;
    Mesh mesh;

    buf = build_tri(&size, 0, 0, 0x81, 0, 0, 0, 2, 0, 0, 0, 2, 0);
    memset(&db, 0, sizeof db);
    memset(&mesh, 0, sizeof mesh);
    CHECK(buf && db_open_memory(buf, size, &db) == 0);
    CHECK(db_load(&db, 0, 0, &mesh) == 0);
    CHECK(mesh.ntris == 1 && mesh.tris[0].two_sided && mesh.tris[0].lit);
    mesh_free(&mesh);
    db_close(&db);
    free(buf);

    buf = build_tri(&size, 0, 0, 0x84, 0, 0, 0, 2, 0, 0, 0, 2, 0);
    memset(&db, 0, sizeof db);
    memset(&mesh, 0, sizeof mesh);
    CHECK(buf && db_open_memory(buf, size, &db) == 0);
    CHECK(db_load(&db, 0, 0, &mesh) == 0);
    CHECK(mesh.ntris == 1 && !mesh.tris[0].lit && !mesh.tris[0].two_sided);
    CHECK(near(mesh.tris[0].normal.z, 1));
    mesh_free(&mesh);
    db_close(&db);
    free(buf);

    /* A LOD whose only face is hidden is still drawn, so it can be inspected. */
    buf = build_tri(&size, 0, 0, 0x82, 0, 0, 0, 2, 0, 0, 0, 2, 0);
    memset(&db, 0, sizeof db);
    memset(&mesh, 0, sizeof mesh);
    CHECK(buf && db_open_memory(buf, size, &db) == 0);
    CHECK(db_load(&db, 0, 0, &mesh) == 0);
    CHECK(mesh.ntris == 1);
    mesh_free(&mesh);
    db_close(&db);
    free(buf);
}

static int covers_point(const Mesh *mesh, float x, float y)
{
    for (int t = 0; t < mesh->ntris; ++t) {
        Vec3 a = mesh->verts[mesh->tris[t].i0];
        Vec3 b = mesh->verts[mesh->tris[t].i1];
        Vec3 c = mesh->verts[mesh->tris[t].i2];
        float c0 = (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
        float c1 = (c.x - b.x) * (y - b.y) - (c.y - b.y) * (x - b.x);
        float c2 = (a.x - c.x) * (y - c.y) - (a.y - c.y) * (x - c.x);
        int pos = (c0 >= -1e-3f) + (c1 >= -1e-3f) + (c2 >= -1e-3f);
        int neg = (c0 <= 1e-3f) + (c1 <= 1e-3f) + (c2 <= 1e-3f);
        if (pos == 3 || neg == 3) {
            return 1;
        }
    }
    return 0;
}

static float tri_area(const Mesh *mesh)
{
    float area = 0.0f;
    for (int t = 0; t < mesh->ntris; ++t) {
        Vec3 a = mesh->verts[mesh->tris[t].i0];
        Vec3 b = mesh->verts[mesh->tris[t].i1];
        Vec3 c = mesh->verts[mesh->tris[t].i2];
        float cross = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        area += cross > 0 ? cross : -cross;
    }
    return area * 0.5f;
}

/* One or two faces in the XY plane, normal +Z. nidx2 == 0 omits the second.
   Indices may repeat the first vertex. */
static int load_outline(const int *xyz, int nvert, const int *idx, int nidx,
                        int flags, const int *idx2, int nidx2, int flags2,
                        Mesh *mesh)
{
    const int nfaces = nidx2 > 0 ? 2 : 1;
    const int root = 0x14;
    const int child = root + 0x20;
    const int leaf = child + 0x24;
    const int lod = leaf + 0x20;
    const int verts = lod + 0x1c;
    const int indices = verts + (nvert + nfaces) * 6;
    const int indices2 = indices + nidx * 2;
    const int face = nidx2 > 0 ? indices2 + nidx2 * 2 : indices + nidx * 2;
    const int footer = face + nfaces * 0x12;
    const int symoff = footer + 6;
    const char syms[] = "root\0cee\0";
    size_t size = (size_t)symoff + sizeof syms;
    unsigned char *buf = calloc(1, size);
    DbFile db;
    int t;
    int rc;
    if (!buf) {
        return -1;
    }
    w32(buf, A10_DB_MAGIC);
    w32(buf + 4, (unsigned)root);
    w16(buf + 8, (int)sizeof syms);
    w32(buf + 10, (unsigned)symoff);
    w16(buf + 14, 1);
    w32(buf + 16, (unsigned)footer);
    buf[root] = 1;
    w16(buf + root + 4, 1);
    w32(buf + root + 8, 1);
    w32(buf + root + 12, (unsigned)child);
    w32(buf + child, 0x40000000u);
    w32(buf + child + 8, 0x40000000u);
    w32(buf + child + 16, 0x40000000u);
    w32(buf + child + 32, (unsigned)leaf);
    buf[leaf] = 2;
    w16(buf + leaf + 2, 5);
    w32(buf + leaf + 20, (unsigned)lod);
    buf[lod] = 3;
    w32(buf + lod + 8, 1000);
    w16(buf + lod + 0x0c, nvert);
    w16(buf + lod + 0x0e, 0);
    w32(buf + lod + 0x10, (unsigned)verts);
    w16(buf + lod + 0x14, nfaces);
    w16(buf + lod + 0x16, nfaces);
    w32(buf + lod + 0x18, (unsigned)face);
    for (t = 0; t < nvert * 3; ++t) {
        w16(buf + verts + t * 2, xyz[t]);
    }
    for (t = 0; t < nfaces; ++t) {
        w16(buf + verts + (nvert + t) * 6 + 4, 16384);
    }
    for (t = 0; t < nidx; ++t) {
        w16(buf + indices + t * 2, idx[t]);
    }
    w16(buf + face, flags);
    w32(buf + face + 4, (unsigned)indices);
    w16(buf + face + 8, nidx);
    if (nidx2 > 0) {
        for (t = 0; t < nidx2; ++t) {
            w16(buf + indices2 + t * 2, idx2[t]);
        }
        w16(buf + face + 0x12, flags2);
        w32(buf + face + 0x12 + 4, (unsigned)indices2);
        w16(buf + face + 0x12 + 8, nidx2);
    }
    buf[footer] = 200;
    buf[footer + 1] = 200;
    buf[footer + 2] = 200;
    memcpy(buf + symoff, syms, sizeof syms);
    memset(&db, 0, sizeof db);
    memset(mesh, 0, sizeof *mesh);
    rc = -1;
    if (db_open_memory(buf, size, &db) == 0) {
        rc = db_load(&db, 0, 0, mesh);
    }
    db_close(&db);
    free(buf);
    return rc;
}

/* C-shaped outline. A fan from vertex 0 covers the notch. */
static void check_concave(void)
{
    const int xyz[] = {
        0, 0, 0, 3, 0, 0, 3, 1, 0, 1, 1, 0, 1, 2, 0, 3, 2, 0, 3, 3, 0, 0, 3, 0
    };
    const int idx[] = {0, 1, 2, 3, 4, 5, 6, 7, 0};
    Mesh mesh;
    CHECK(load_outline(xyz, 8, idx, 9, 0x80, NULL, 0, 0, &mesh) == 0);
    CHECK(near(tri_area(&mesh), 7.0f));
    CHECK(covers_point(&mesh, 0.5f, 0.5f));
    CHECK(covers_point(&mesh, 0.5f, 1.5f));
    CHECK(covers_point(&mesh, 0.5f, 2.5f));
    CHECK(!covers_point(&mesh, 2.0f, 1.5f));
    mesh_free(&mesh);
}

/* The sun visits every third vertex of an octagon. Check the centre,
   each ray and the gaps against the span filler's even-odd rule. */
static void check_sun(void)
{
    const Vec3 star[] = {
        {0, 10, 0}, {-7, -7, 0}, {10, 0, 0}, {-7, 7, 0},
        {0, -10, 0}, {7, 7, 0}, {-10, 0, 0}, {7, -7, 0}
    };
    Mesh mesh = {0};
    int vcap = 0, tcap = 0;
    CHECK(mesh_append_face(&mesh, &vcap, &tcap, star, 8, (Rgb){0}) == 0);
    for (float y = -9.75f; y < 10; y += 0.5f) {
        for (float x = -9.875f; x < 10; x += 0.5f) {
            int inside = 0;
            for (int i = 0; i < 8; ++i) {
                Vec3 a = star[i], b = star[(i + 1) % 8];
                if ((a.y > y) != (b.y > y) &&
                    x < a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y)) {
                    inside ^= 1;
                }
            }
            CHECK(covers_point(&mesh, x, y) == inside);
        }
    }
    mesh_free(&mesh);
}

/* Square frame: the outline runs into the hole and back along the same edge. */
static void check_frame(void)
{
    const int xyz[] = {
        0, 0, 0, 5, 0, 0, 5, 5, 0, 0, 5, 0, 0, 1, 0, 1, 1, 0,
        1, 4, 0, 4, 4, 0, 4, 1, 0, 1, 1, 0, 0, 1, 0, 0, 0, 0
    };
    const int idx[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 0};
    Mesh mesh;
    CHECK(load_outline(xyz, 12, idx, 12, 0x80, NULL, 0, 0, &mesh) == 0);
    CHECK(near(tri_area(&mesh), 16.0f));
    CHECK(covers_point(&mesh, 0.5f, 2.5f));
    CHECK(covers_point(&mesh, 2.5f, 0.5f));
    CHECK(!covers_point(&mesh, 2.5f, 2.5f));
    mesh_free(&mesh);
}

static void check_points(void)
{
    const int xyz[] = {0, 0, 0, 100, 0, 0, 100, 100, 0, 0, 100, 0};
    const int idx[] = {0, 1, 2, 3};
    const int flags[] = {0xa5, 0xc1, 0xe1};
    Mesh mesh;
    for (int pixels = 0; pixels <= 2; ++pixels) {
        CHECK(load_outline(xyz, 4, idx, 4, flags[pixels], NULL, 0, 0, &mesh) == 0);
        CHECK(mesh.nverts == 4 && mesh.ntris == 0 && mesh.npoints == 4);
        for (int i = 0; i < mesh.npoints; ++i) {
            CHECK(mesh.points[i].index == i);
            CHECK(mesh.points[i].pixels == pixels);
            CHECK(near(mesh.points[i].color.r, 200 / 255.0f));
        }
        mesh_free(&mesh);
    }
    CHECK(load_outline(xyz, 4, idx, 4, 0xc1, idx, 4, 0x82, &mesh) == 0);
    CHECK(mesh.ntris == 0 && mesh.npoints == 4);
    mesh_free(&mesh);
}

/* The hidden twin of a visible face stays out. A lone hidden face is drawn. */
static void check_hidden_pair(void)
{
    const int xyz[] = {0, 0, 0, 2, 0, 0, 2, 2, 0, 0, 2, 0};
    const int shown[] = {0, 1, 2};
    const int hidden[] = {0, 2, 3};
    Mesh mesh;
    CHECK(load_outline(xyz, 4, shown, 3, 0x80, hidden, 3, 0x82, &mesh) == 0);
    CHECK(mesh.ntris == 1);
    CHECK(mesh.tris[0].i0 == 0 && mesh.tris[0].i1 == 1 && mesh.tris[0].i2 == 2);
    mesh_free(&mesh);
}

static void check_scene(void)
{
    size_t size;
    unsigned char *buf = build_tri(&size, 0, 0, 0x80, 0, 0, 0, 1, 0, 0, 0, 1, 0);
    DbFile terrain = {0}, db = {0};
    Scene scene = {0};
    CHECK(buf && db_open_memory(buf, size, &terrain) == 0);
    if (!buf) return;

    /* Parent rotates X into Z. Both references to the original root
       must survive, even though its leaf only needs one mesh. */
    unsigned parent = (unsigned)size;
    unsigned first = parent + 0x20, second = first + 0x24;
    size += 0x20 + 2 * 0x24;
    unsigned char *next = realloc(buf, size);
    CHECK(next);
    if (!next) {
        free(buf);
        db_close(&terrain);
        return;
    }
    buf = next;
    memset(buf + parent, 0, size - parent);
    w32(buf + 4, parent);
    buf[parent] = 1;
    w16(buf + parent + 2, 9); /* mgColor */
    w16(buf + parent + 4, 2);
    w32(buf + parent + 12, first);
    w16(buf + first, 7);
    w16(buf + first + 6, 16384);
    w16(buf + first + 10, 16384);
    w16(buf + first + 14, -16384);
    w32(buf + first + 20, 100);
    w32(buf + first + 32, 0x14);
    memcpy(buf + second, buf + first, 0x24);
    w32(buf + second + 20, 200);

    /* Child rotates Y into Z, so its transformed Y axis points to -X. */
    unsigned child = 0x34;
    w16(buf + child, 7);
    w16(buf + child + 10, 0);
    w16(buf + child + 12, 16384);
    w16(buf + child + 16, -16384);
    w16(buf + child + 18, 0);
    w32(buf + child + 20, 3);
    w32(buf + child + 24, 4);
    w32(buf + child + 28, 5);
    CHECK(db_open_memory(buf, size, &db) == 0);
    CHECK(db.ngroups == 2);
    CHECK(db_load_group(&db, "mgColor", 2, NULL, &scene) == 0);
    CHECK(scene.ninstances == 2 && scene.nmeshes == 1);
    if (scene.ninstances == 2) {
        const Placement *p = &scene.instances[0].placement;
        CHECK(near(p->pos.x, 95) && near(p->pos.y, 4) && near(p->pos.z, 3));
        CHECK(near(p->x.z, 1) && near(p->y.x, -1) && near(p->z.y, -1));
        CHECK(near(scene.instances[1].placement.pos.x, 195));
        CHECK(scene.instances[0].mesh == scene.instances[1].mesh);
        CHECK(near(scene.center.x, 144.5f) && near(scene.radius, 51));
    }
    CHECK(db_load_group(&db, "root", 0, &terrain, &scene) == 0);
    CHECK(scene.nmeshes == 2 && scene.ninstances == 2);
    if (scene.ninstances == 2) {
        CHECK(near(scene.instances[0].placement.pos.x, 95));
        CHECK(near(scene.instances[1].placement.pos.x, 0));
        CHECK(near(scene.center.x, 94.5f) && near(scene.radius, 1));
        CHECK(scene.extent > 90);
    }
    CHECK(db_load_group(&db, "missing", 0, NULL, &scene) != 0);
    CHECK(!scene.meshes && !scene.instances);
    db_close(&db);

    w32(buf + second + 32, parent);
    CHECK(db_open_memory(buf, size, &db) == 0);
    CHECK(db_load_group(&db, "mgColor", 0, NULL, &scene) != 0);
    CHECK(!scene.meshes && !scene.instances);
    scene_free(&scene);
    db_close(&db);
    db_close(&terrain);
    free(buf);
}

static void check_bad_magic(void)
{
    unsigned char junk[32];
    memset(junk, 0, sizeof junk);
    DbFile db;
    CHECK(db_open_memory(junk, sizeof junk, &db) != 0);
    db_close(&db);
}

int main(void)
{
    check_triangle();
    check_bad_index();
    check_negative_exponent();
    check_face_flags();
    check_concave();
    check_sun();
    check_frame();
    check_points();
    check_hidden_pair();
    check_scene();
    check_bad_magic();
    if (failures) {
        fprintf(stderr, "%d checks failed\n", failures);
        return 1;
    }
    return 0;
}
