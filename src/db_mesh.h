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
    int index;
    Rgb color;
    int pixels; /* 0 selects the depth-dependent size. */
} MeshPoint;

typedef struct {
    Vec3 *verts;
    int nverts;
    Tri *tris;
    int ntris;
    MeshPoint *points;
    int npoints;
    bool level_points; /* Point-only leaf in a horizontal plane. */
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
    Vec3 x, y, z, pos;
} Placement;

typedef struct {
    int mesh;
    Placement placement;
} Instance;

typedef struct {
    Mesh *meshes;
    int nmeshes;
    Instance *instances;
    int ninstances;
    int first_terrain; /* Start drawing here, then wrap to the selected group. */
    Vec3 center;
    float radius; /* Framing sphere for the selected group. */
    float extent; /* Radius including optional terrain. */
    bool group;
} Scene;

typedef struct {
    char *name;
    uint32_t offset;
    Placement world; /* First path from the root. */
} DbGroupInfo;

typedef struct {
    unsigned char *data;
    size_t size;
    uint16_t footer_count;
    uint32_t footer_off;
    DbMeshInfo *meshes;
    int nmeshes;
    DbGroupInfo *groups;
    int ngroups;
} DbFile;

/* Append a flat polygon of up to 150 vertices, splitting concave faces as needed. The
   capacities track the growable vertex and triangle arrays. */
int mesh_append_face(Mesh *mesh, int *vcap, int *tcap, const Vec3 *vertices,
                     int count, Rgb color);
void mesh_free(Mesh *mesh);
void mesh_finish(Mesh *mesh);

int db_open(const char *path, DbFile *db);
int db_open_memory(const void *bytes, size_t size, DbFile *db);
void db_close(DbFile *db);
int db_find(const DbFile *db, const char *name);
/* mesh must be zeroed, or a mesh previously returned by db_load.
   On failure it is left empty. lod is 0, 1 or 2. */
int db_load(const DbFile *db, int index, int lod, Mesh *mesh);

/* Shared leaves are loaded once, at the preferred LOD when present.
   The scene must be zeroed or previously returned by db_load_group. */
int db_load_group(const DbFile *db, const char *name, int lod,
                  const DbFile *terrain, Scene *scene);
void scene_free(Scene *scene);

#endif
