/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "db_mesh.h"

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
static unsigned char *build_tri(size_t *size, int bad, int exponent,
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
    w16(buf + FACE, 0x80);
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
    unsigned char *buf = build_tri(&size, 0, 5, 0, 0, 0, 32, 0, 0, 0, 32, 0);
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
    unsigned char *buf = build_tri(&size, 1, 5, 0, 0, 0, 32, 0, 0, 0, 32, 0);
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
    unsigned char *buf = build_tri(&size, 0, -3, 4, -2, 1, 12, 0, 0, 0, 8, 0);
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
    check_bad_magic();
    if (failures) {
        fprintf(stderr, "%d checks failed\n", failures);
        return 1;
    }
    return 0;
}
