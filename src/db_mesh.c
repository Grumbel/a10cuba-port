/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "db_mesh.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* On-disk layout shared with tools/a10db.py and tools/a10mesh.py.
   One leaf is one mesh, in model space. LOD 0 is the nearest. */

static uint16_t ru16(const unsigned char *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t ru32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int16_t ri16(const unsigned char *p)
{
    return (int16_t)ru16(p);
}

static int32_t ri32(const unsigned char *p)
{
    return (int32_t)ru32(p);
}

static int in_range(size_t size, uint32_t off, size_t bytes)
{
    return (size_t)off <= size && bytes <= size - (size_t)off;
}

static void *grow(void *ptr, int count, int *cap, size_t elem)
{
    if (count < *cap) {
        return ptr;
    }
    int next = *cap ? *cap * 2 : 16;
    while (next <= count) {
        if (next > 100000000) {
            return NULL;
        }
        next *= 2;
    }
    void *out = realloc(ptr, (size_t)next * elem);
    if (!out) {
        return NULL;
    }
    *cap = next;
    return out;
}

void mesh_free(Mesh *mesh)
{
    free(mesh->verts);
    free(mesh->tris);
    memset(mesh, 0, sizeof *mesh);
}

void mesh_finish(Mesh *mesh)
{
    Vec3 lo = mesh->verts[0];
    Vec3 hi = mesh->verts[0];
    for (int i = 1; i < mesh->nverts; ++i) {
        Vec3 v = mesh->verts[i];
        if (v.x < lo.x) lo.x = v.x;
        if (v.y < lo.y) lo.y = v.y;
        if (v.z < lo.z) lo.z = v.z;
        if (v.x > hi.x) hi.x = v.x;
        if (v.y > hi.y) hi.y = v.y;
        if (v.z > hi.z) hi.z = v.z;
    }
    mesh->center = (Vec3){(lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f,
                          (lo.z + hi.z) * 0.5f};
    mesh->radius = 1.0f;
    for (int i = 0; i < mesh->nverts; ++i) {
        float dx = mesh->verts[i].x - mesh->center.x;
        float dy = mesh->verts[i].y - mesh->center.y;
        float dz = mesh->verts[i].z - mesh->center.z;
        float dist = sqrtf(dx * dx + dy * dy + dz * dz);
        if (dist > mesh->radius) {
            mesh->radius = dist;
        }
    }
}

static float lod_scale(int exponent)
{
    if (exponent >= 0) {
        return 1.0f / (float)(1u << exponent);
    }
    return (float)(1u << -exponent);
}

static const char *shown(const char *name)
{
    return name[0] ? name : "(unnamed)";
}

typedef struct {
    int32_t min_dist, max_dist;
    int count, faces, exponent;
    uint32_t vptr, fptr;
} LodHdr;

static int read_lod(const DbFile *db, uint32_t off, LodHdr *hdr)
{
    if (!in_range(db->size, off, 0x1c)) {
        return -1;
    }
    const unsigned char *p = db->data + off;
    hdr->min_dist = ri32(p + 4);
    hdr->max_dist = ri32(p + 8);
    hdr->count = ri16(p + 0x0c);
    hdr->exponent = ri16(p + 0x0e);
    hdr->vptr = ru32(p + 0x10);
    hdr->faces = ri16(p + 0x16);
    hdr->fptr = ru32(p + 0x18);
    if (hdr->count <= 0 || hdr->faces <= 0) {
        return -1;
    }
    if (hdr->exponent < -16 || hdr->exponent > 24) {
        return -1;
    }
    size_t vbytes = (size_t)(hdr->count + hdr->faces) * 6u;
    size_t fbytes = (size_t)hdr->faces * 0x12u;
    if (!in_range(db->size, hdr->vptr, vbytes) ||
        !in_range(db->size, hdr->fptr, fbytes)) {
        return -1;
    }
    return 0;
}

static char *symbol_dup(const unsigned char *data, size_t size, uint32_t symoff,
                        unsigned symsz, unsigned sid)
{
    if (sid >= symsz) {
        return NULL;
    }
    size_t start = (size_t)symoff + sid;
    size_t limit = (size_t)symoff + symsz;
    if (start > size) {
        return NULL;
    }
    if (limit > size) {
        limit = size;
    }
    size_t end = start;
    while (end < limit && data[end] != 0) {
        ++end;
    }
    size_t n = end - start;
    char *out = malloc(n + 1);
    if (!out) {
        return NULL;
    }
    memcpy(out, data + start, n);
    out[n] = '\0';
    return out;
}

static int record_leaf(DbFile *db, int *cap, uint32_t off, char *name)
{
    uint32_t lod_off[3] = {0, 0, 0};
    int any = 0;
    for (int i = 0; i < 3; ++i) {
        uint32_t ptr = ru32(db->data + off + 0x14 + (unsigned)i * 4u);
        LodHdr hdr;
        if (ptr == 0) {
            continue;
        }
        if (read_lod(db, ptr, &hdr) != 0) {
            fprintf(stderr, "%s LOD %d is unreadable, skipping it\n", shown(name), i);
            continue;
        }
        lod_off[i] = ptr;
        any = 1;
    }
    if (!any) {
        free(name);
        return 0;
    }
    void *fresh = grow(db->meshes, db->nmeshes, cap, sizeof(DbMeshInfo));
    if (!fresh) {
        fprintf(stderr, "out of memory\n");
        free(name);
        return -1;
    }
    db->meshes = fresh;
    DbMeshInfo *info = &db->meshes[db->nmeshes++];
    info->name = name;
    info->leaf = off;
    info->lod_off[0] = lod_off[0];
    info->lod_off[1] = lod_off[1];
    info->lod_off[2] = lod_off[2];
    return 0;
}

typedef struct {
    uint32_t *offs;
    int n, cap;
} Seen;

static int walk(DbFile *db, int *mesh_cap, uint32_t off, Seen *seen,
                uint32_t symoff, unsigned symsz)
{
    for (int i = 0; i < seen->n; ++i) {
        if (seen->offs[i] == off) {
            return 0;
        }
    }
    void *fresh = grow(seen->offs, seen->n, &seen->cap, sizeof(uint32_t));
    if (!fresh) {
        fprintf(stderr, "out of memory\n");
        return -1;
    }
    seen->offs = fresh;
    seen->offs[seen->n++] = off;
    if (!in_range(db->size, off, 0x20)) {
        fprintf(stderr, "node at %#x is outside the file\n", off);
        return -1;
    }
    unsigned kind = db->data[off];
    if (kind == 1) {
        unsigned count = ru16(db->data + off + 4);
        uint32_t children = ru32(db->data + off + 12);
        if (count > 0 &&
            !in_range(db->size, children, (size_t)count * 0x24u)) {
            fprintf(stderr, "group at %#x has a child array outside the file\n", off);
            return -1;
        }
        for (unsigned i = 0; i < count; ++i) {
            uint32_t child = ru32(db->data + children + i * 0x24u + 0x20u);
            if (walk(db, mesh_cap, child, seen, symoff, symsz) != 0) {
                return -1;
            }
        }
        return 0;
    }
    if (kind != 2) {
        fprintf(stderr, "node at %#x has type %u\n", off, kind);
        return -1;
    }
    unsigned sid = ru16(db->data + off + 2);
    char *name = symbol_dup(db->data, db->size, symoff, symsz, sid);
    if (!name) {
        name = strdup("");
        if (!name) {
            fprintf(stderr, "out of memory\n");
            return -1;
        }
    }
    return record_leaf(db, mesh_cap, off, name);
}

static int cmp_mesh(const void *a, const void *b)
{
    const DbMeshInfo *ma = a;
    const DbMeshInfo *mb = b;
    int order = strcmp(ma->name, mb->name);
    if (order != 0) {
        return order;
    }
    if (ma->leaf < mb->leaf) {
        return -1;
    }
    if (ma->leaf > mb->leaf) {
        return 1;
    }
    return 0;
}

void db_close(DbFile *db)
{
    if (!db) {
        return;
    }
    for (int i = 0; i < db->nmeshes; ++i) {
        free(db->meshes[i].name);
    }
    free(db->meshes);
    free(db->data);
    memset(db, 0, sizeof *db);
}

int db_open_memory(const void *bytes, size_t size, DbFile *db)
{
    memset(db, 0, sizeof *db);
    if (size < 20 || size > 0xffffffffu) {
        fprintf(stderr, "not an A-10 Cuba db\n");
        return -1;
    }
    db->data = malloc(size);
    if (!db->data) {
        fprintf(stderr, "out of memory\n");
        return -1;
    }
    memcpy(db->data, bytes, size);
    db->size = size;
    if (ru32(db->data) != A10_DB_MAGIC) {
        fprintf(stderr, "not an A-10 Cuba db (bad magic)\n");
        db_close(db);
        return -1;
    }
    uint32_t data_off = ru32(db->data + 4);
    unsigned symsz = ru16(db->data + 8);
    uint32_t symoff = ru32(db->data + 10);
    db->footer_count = ru16(db->data + 14);
    db->footer_off = ru32(db->data + 16);
    if ((symsz && !in_range(size, symoff, symsz)) ||
        (db->footer_count &&
         !in_range(size, db->footer_off, (size_t)db->footer_count * 6u))) {
        fprintf(stderr, "database header points outside the file\n");
        db_close(db);
        return -1;
    }
    Seen seen = {0};
    int mesh_cap = 0;
    if (walk(db, &mesh_cap, data_off, &seen, symoff, symsz) != 0) {
        free(seen.offs);
        db_close(db);
        return -1;
    }
    free(seen.offs);
    if (db->nmeshes == 0) {
        fprintf(stderr, "no meshes in database\n");
        db_close(db);
        return -1;
    }
    qsort(db->meshes, (size_t)db->nmeshes, sizeof(DbMeshInfo), cmp_mesh);
    return 0;
}

int db_open(const char *path, DbFile *db)
{
    memset(db, 0, sizeof *db);
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "cannot open %s\n", path);
        return -1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fprintf(stderr, "cannot read %s\n", path);
        fclose(fp);
        return -1;
    }
    long length = ftell(fp);
    if (length < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fprintf(stderr, "cannot read %s\n", path);
        fclose(fp);
        return -1;
    }
    unsigned char *data = malloc(length ? (size_t)length : 1);
    if (!data) {
        fprintf(stderr, "out of memory\n");
        fclose(fp);
        return -1;
    }
    size_t got = fread(data, 1, (size_t)length, fp);
    fclose(fp);
    if (got != (size_t)length) {
        fprintf(stderr, "cannot read %s\n", path);
        free(data);
        return -1;
    }
    int rc = db_open_memory(data, (size_t)length, db);
    free(data);
    return rc;
}

int db_find(const DbFile *db, const char *name)
{
    for (int i = 0; i < db->nmeshes; ++i) {
        if (strcmp(db->meshes[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int add_tri(Mesh *mesh, int *tcap, int i0, int i1, int i2, Vec3 normal,
                   bool lit, Rgb color)
{
    void *fresh = grow(mesh->tris, mesh->ntris, tcap, sizeof(Tri));
    if (!fresh) {
        fprintf(stderr, "out of memory\n");
        return -1;
    }
    mesh->tris = fresh;
    Tri *tri = &mesh->tris[mesh->ntris++];
    tri->i0 = i0;
    tri->i1 = i1;
    tri->i2 = i2;
    tri->normal = normal;
    tri->lit = lit;
    tri->color = color;
    return 0;
}

int db_load(const DbFile *db, int index, int lod, Mesh *mesh)
{
    /* mesh must be zeroed, or a mesh previously returned by db_load. */
    mesh_free(mesh);
    if (index < 0 || index >= db->nmeshes || lod < 0 || lod > 2) {
        fprintf(stderr, "mesh selection is out of range\n");
        return -1;
    }
    const DbMeshInfo *info = &db->meshes[index];
    uint32_t off = info->lod_off[lod];
    if (!off) {
        fprintf(stderr, "LOD %d is not present on %s\n", lod, shown(info->name));
        return -1;
    }
    LodHdr hdr;
    if (read_lod(db, off, &hdr) != 0) {
        fprintf(stderr, "%s LOD %d is unreadable\n", shown(info->name), lod);
        return -1;
    }
    float scale = lod_scale(hdr.exponent);
    int vcap = 0;
    for (int i = 0; i < hdr.count; ++i) {
        const unsigned char *p = db->data + hdr.vptr + (size_t)i * 6u;
        void *fresh = grow(mesh->verts, mesh->nverts, &vcap, sizeof(Vec3));
        if (!fresh) {
            fprintf(stderr, "out of memory\n");
            mesh_free(mesh);
            return -1;
        }
        mesh->verts = fresh;
        mesh->verts[mesh->nverts++] = (Vec3){
            ri16(p) * scale, ri16(p + 2) * scale, ri16(p + 4) * scale};
    }
    int tcap = 0;
    int *poly = NULL;
    int poly_cap = 0;
    const unsigned char *faces = db->data + hdr.fptr;
    for (int f = 0; f < hdr.faces; ++f) {
        const unsigned char *rec = faces + (size_t)f * 0x12u;
        unsigned color = ru16(rec + 2);
        uint32_t ip = ru32(rec + 4);
        unsigned nvert = ru16(rec + 8);
        if (nvert < 1 || !in_range(db->size, ip, (size_t)nvert * 2u)) {
            fprintf(stderr, "%s LOD %d face %d index list is outside the file\n",
                    shown(info->name), lod, f);
            free(poly);
            mesh_free(mesh);
            return -1;
        }
        if ((int)nvert > poly_cap) {
            int *fresh = realloc(poly, (size_t)nvert * sizeof(int));
            if (!fresh) {
                fprintf(stderr, "out of memory\n");
                free(poly);
                mesh_free(mesh);
                return -1;
            }
            poly = fresh;
            poly_cap = (int)nvert;
        }
        int n = 0;
        int limit = (int)nvert;
        if (limit >= 2 &&
            ru16(db->data + ip) == ru16(db->data + ip + (nvert - 1u) * 2u)) {
            --limit;
        }
        for (int k = 0; k < limit; ++k) {
            unsigned ix = ru16(db->data + ip + (unsigned)k * 2u);
            if (ix >= (unsigned)hdr.count) {
                fprintf(stderr, "%s LOD %d face %d indexes a missing vertex\n",
                        shown(info->name), lod, f);
                free(poly);
                mesh_free(mesh);
                return -1;
            }
            if (n == 0 || poly[n - 1] != (int)ix) {
                poly[n++] = (int)ix;
            }
        }
        if (n < 3) {
            continue;
        }
        const unsigned char *np = db->data + hdr.vptr +
                                  (size_t)(hdr.count + f) * 6u;
        float nx = ri16(np);
        float ny = ri16(np + 2);
        float nz = ri16(np + 4);
        float len = sqrtf(nx * nx + ny * ny + nz * nz);
        Vec3 normal = {0, 0, 0};
        bool lit = len > 0.0f;
        if (lit) {
            normal = (Vec3){nx / len, ny / len, nz / len};
        }
        Rgb rgb = {0.5f, 0.5f, 0.5f};
        if (color < db->footer_count) {
            const unsigned char *c = db->data + db->footer_off + (size_t)color * 6u;
            rgb = (Rgb){c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f};
        }
        for (int k = 1; k + 1 < n; ++k) {
            if (add_tri(mesh, &tcap, poly[0], poly[k], poly[k + 1], normal, lit,
                        rgb) != 0) {
                free(poly);
                mesh_free(mesh);
                return -1;
            }
        }
    }
    free(poly);
    if (!mesh->nverts || !mesh->ntris) {
        fprintf(stderr, "%s LOD %d has no triangles\n", shown(info->name), lod);
        mesh_free(mesh);
        return -1;
    }
    mesh->min_dist = hdr.min_dist;
    mesh->max_dist = hdr.max_dist;
    mesh_finish(mesh);
    return 0;
}
