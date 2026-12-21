/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#ifndef A10_DB_MESH_H
#define A10_DB_MESH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define A10_DB_MAGIC 0x1A4F92EDu

typedef struct {
    float x, y, z;
} Vec3;

typedef struct {
    float r, g, b;
} Rgb;

typedef struct {
    int i0, i1, i2;
    Vec3 normal;
    bool lit;
    bool two_sided;
    Rgb color;
} Tri;

typedef struct {
    Vec3 *verts;
    int nverts;
    Tri *tris;
    int ntris;
    Vec3 center;
    float radius;
    int min_dist;
    int max_dist;
} Mesh;

typedef struct {
    char *name;
    uint32_t leaf;
    uint32_t lod_off[3];
} DbMeshInfo;

typedef struct {
    unsigned char *data;
    size_t size;
    uint16_t footer_count;
    uint32_t footer_off;
    DbMeshInfo *meshes;
    int nmeshes;
} DbFile;

void mesh_free(Mesh *mesh);
void mesh_finish(Mesh *mesh);

int db_open(const char *path, DbFile *db);
int db_open_memory(const void *bytes, size_t size, DbFile *db);
void db_close(DbFile *db);
int db_find(const DbFile *db, const char *name);
/* mesh must be zeroed, or a mesh previously returned by db_load.
   On failure it is left empty. lod is 0, 1 or 2. */
int db_load(const DbFile *db, int index, int lod, Mesh *mesh);

#endif
