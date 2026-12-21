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

static const Placement identity = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0, 0, 0}};

static Vec3 rotate(const Placement *p, Vec3 v)
{
    return (Vec3){
        v.x * p->x.x + v.y * p->y.x + v.z * p->z.x,
        v.x * p->x.y + v.y * p->y.y + v.z * p->z.y,
        v.x * p->x.z + v.y * p->y.z + v.z * p->z.z
    };
}

static Vec3 place(const Placement *p, Vec3 v)
{
    Vec3 r = rotate(p, v);
    return (Vec3){r.x + p->pos.x, r.y + p->pos.y, r.z + p->pos.z};
}

static Vec3 axis(const unsigned char *p)
{
    return (Vec3){ri16(p) / 16384.0f, ri16(p + 2) / 16384.0f, ri16(p + 4) / 16384.0f};
}

/* FUN_100446b0 composes the child's basis and origin with its parent. */
static Placement compose(const Placement *parent, const unsigned char *entry)
{
    Vec3 pos = {ri32(entry + 20), ri32(entry + 24), ri32(entry + 28)};
    return (Placement){
        rotate(parent, axis(entry + 2)),
        rotate(parent, axis(entry + 8)),
        rotate(parent, axis(entry + 14)),
        place(parent, pos)
    };
}

typedef struct {
    uint32_t *offs;
    int n, cap, group_cap;
} Seen;

enum { MAX_DEPTH = 128 };

static int walk(DbFile *db, int *mesh_cap, uint32_t off, Seen *seen,
                uint32_t symoff, unsigned symsz, Placement world, int depth)
{
    if (depth > MAX_DEPTH) {
        fprintf(stderr, "database nesting too deep\n");
        return -1;
    }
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
    if (kind != 1 && kind != 2) {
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
    if (kind == 1) {
        unsigned count = ru16(db->data + off + 4);
        uint32_t children = ru32(db->data + off + 12);
        if (count > 0 &&
            !in_range(db->size, children, (size_t)count * 0x24u)) {
            fprintf(stderr, "group at %#x has a child array outside the file\n", off);
            free(name);
            return -1;
        }
        fresh = grow(db->groups, db->ngroups, &seen->group_cap, sizeof(DbGroupInfo));
        if (!fresh) {
            free(name);
            return -1;
        }
        db->groups = fresh;
        db->groups[db->ngroups++] = (DbGroupInfo){name, off, world};
        for (unsigned i = 0; i < count; ++i) {
            const unsigned char *entry = db->data + children + i * 0x24u;
            if (walk(db, mesh_cap, ru32(entry + 32), seen, symoff, symsz,
                     compose(&world, entry), depth + 1) != 0) {
                return -1;
            }
        }
        return 0;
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
    for (int i = 0; i < db->ngroups; ++i) {
        free(db->groups[i].name);
    }
    free(db->groups);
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
    if (walk(db, &mesh_cap, data_off, &seen, symoff, symsz, identity, 0) != 0) {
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
                   bool lit, bool two_sided, Rgb color)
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
    tri->two_sided = two_sided;
    tri->color = color;
    return 0;
}

/* The game fills each face by walking its edges into per-scanline buckets
   (FUN_1001c9b0) and painting between paired crossings. A fan from the first
   vertex crosses the notches, and an ear clip fills the hole when the outline
   runs out along a girder and back along the same edge. */
static void project(Vec3 p, int axis, float *u, float *v)
{
    if (axis == 0) {
        *u = p.y;
        *v = p.z;
    } else if (axis == 1) {
        *u = p.z;
        *v = p.x;
    } else {
        *u = p.x;
        *v = p.y;
    }
}

static int fan_tris(Mesh *mesh, int *tcap, const int *poly, int n, Vec3 normal,
                    bool lit, bool two_sided, Rgb color)
{
    for (int k = 1; k + 1 < n; ++k) {
        if (add_tri(mesh, tcap, poly[0], poly[k], poly[k + 1], normal, lit,
                    two_sided, color) != 0) {
            return -1;
        }
    }
    return 0;
}

static int cmp_float(const void *a, const void *b)
{
    float da = *(const float *)a;
    float db = *(const float *)b;
    if (da < db) {
        return -1;
    }
    if (da > db) {
        return 1;
    }
    return 0;
}

typedef struct {
    float xm, x0, x1, t0, t1;
    int ia, ib;
} SlabEdge;

static int cmp_slab(const void *a, const void *b)
{
    const SlabEdge *ea = a;
    const SlabEdge *eb = b;
    if (ea->xm < eb->xm) {
        return -1;
    }
    if (ea->xm > eb->xm) {
        return 1;
    }
    float da = ea->x1 - ea->x0;
    float db = eb->x1 - eb->x0;
    if (da < db) {
        return -1;
    }
    if (da > db) {
        return 1;
    }
    return 0;
}

static int add_vert(Mesh *mesh, int *vcap, Vec3 p, int *out)
{
    void *fresh = grow(mesh->verts, mesh->nverts, vcap, sizeof(Vec3));
    if (!fresh) {
        fprintf(stderr, "out of memory\n");
        return -1;
    }
    mesh->verts = fresh;
    *out = mesh->nverts;
    mesh->verts[mesh->nverts++] = p;
    return 0;
}

static int corner_index(Mesh *mesh, int *vcap, int ia, int ib, float t, int *out)
{
    if (t <= 1e-5f) {
        *out = ia;
        return 0;
    }
    if (t >= 1.0f - 1e-5f) {
        *out = ib;
        return 0;
    }
    Vec3 a = mesh->verts[ia];
    Vec3 b = mesh->verts[ib];
    Vec3 p = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    return add_vert(mesh, vcap, p, out);
}

static int emit_pair(Mesh *mesh, int *vcap, int *tcap, const SlabEdge *left,
                     const SlabEdge *right, int positive, Vec3 normal, bool lit,
                     bool two_sided, Rgb color)
{
    int lb, rb, lt, rt;
    if (corner_index(mesh, vcap, left->ia, left->ib, left->t0, &lb) != 0 ||
        corner_index(mesh, vcap, right->ia, right->ib, right->t0, &rb) != 0 ||
        corner_index(mesh, vcap, left->ia, left->ib, left->t1, &lt) != 0 ||
        corner_index(mesh, vcap, right->ia, right->ib, right->t1, &rt) != 0) {
        return -1;
    }
    if (positive) {
        if (lb != rb && rb != rt &&
            add_tri(mesh, tcap, lb, rb, rt, normal, lit, two_sided, color) != 0) {
            return -1;
        }
        if (lb != rt && rt != lt &&
            add_tri(mesh, tcap, lb, rt, lt, normal, lit, two_sided, color) != 0) {
            return -1;
        }
    } else {
        if (lb != lt && lt != rt &&
            add_tri(mesh, tcap, lb, lt, rt, normal, lit, two_sided, color) != 0) {
            return -1;
        }
        if (lb != rt && rt != rb &&
            add_tri(mesh, tcap, lb, rt, rb, normal, lit, two_sided, color) != 0) {
            return -1;
        }
    }
    return 0;
}

static int triangulate(Mesh *mesh, int *vcap, int *tcap, const int *poly, int n,
                       Vec3 normal, bool lit, bool two_sided, Rgb color)
{
    if (n < 3) {
        return 0;
    }
    if (n == 3) {
        return add_tri(mesh, tcap, poly[0], poly[1], poly[2], normal, lit,
                       two_sided, color);
    }
    float nx = 0.0f;
    float ny = 0.0f;
    float nz = 0.0f;
    for (int i = 0; i < n; ++i) {
        Vec3 a = mesh->verts[poly[i]];
        Vec3 b = mesh->verts[poly[(i + 1) % n]];
        nx += (a.y - b.y) * (a.z + b.z);
        ny += (a.z - b.z) * (a.x + b.x);
        nz += (a.x - b.x) * (a.y + b.y);
    }
    float ax = fabsf(nx);
    float ay = fabsf(ny);
    float az = fabsf(nz);
    int axis = 2;
    if (ax >= ay && ax >= az) {
        axis = 0;
    } else if (ay >= az) {
        axis = 1;
    }
    if (ax + ay + az == 0.0f) {
        return fan_tris(mesh, tcap, poly, n, normal, lit, two_sided, color);
    }
    float *u = malloc((size_t)n * sizeof(float) * 2);
    float *ys = malloc((size_t)n * sizeof(float));
    SlabEdge *active = malloc((size_t)n * sizeof(SlabEdge));
    if (!u || !ys || !active) {
        fprintf(stderr, "out of memory\n");
        free(u);
        free(ys);
        free(active);
        return -1;
    }
    float *v = u + n;
    float umin = 0.0f;
    float umax = 0.0f;
    float vmin = 0.0f;
    float vmax = 0.0f;
    float area = 0.0f;
    for (int i = 0; i < n; ++i) {
        project(mesh->verts[poly[i]], axis, &u[i], &v[i]);
        if (i == 0 || u[i] < umin) {
            umin = u[i];
        }
        if (i == 0 || u[i] > umax) {
            umax = u[i];
        }
        if (i == 0 || v[i] < vmin) {
            vmin = v[i];
        }
        if (i == 0 || v[i] > vmax) {
            vmax = v[i];
        }
        ys[i] = v[i];
    }
    for (int i = 0; i < n; ++i) {
        area += u[i] * v[(i + 1) % n] - u[(i + 1) % n] * v[i];
    }
    float span_u = umax - umin;
    float span_v = vmax - vmin;
    float span2 = span_u * span_u + span_v * span_v;
    float eps = 1e-8f * (span2 > 1.0f ? sqrtf(span2) : 1.0f);
    if (fabsf(area) <= eps * eps) {
        free(u);
        free(ys);
        free(active);
        return fan_tris(mesh, tcap, poly, n, normal, lit, two_sided, color);
    }
    int positive = area > 0.0f;
    int convex = 1;
    for (int i = 0; i < n; ++i) {
        int ip = (i + n - 1) % n;
        int inx = (i + 1) % n;
        float turn = (u[i] - u[ip]) * (v[inx] - v[i]) - (v[i] - v[ip]) * (u[inx] - u[i]);
        if (turn * area < -eps * eps) {
            convex = 0;
            break;
        }
    }
    if (convex) {
        free(u);
        free(ys);
        free(active);
        return fan_tris(mesh, tcap, poly, n, normal, lit, two_sided, color);
    }
    qsort(ys, (size_t)n, sizeof(float), cmp_float);
    int nys = 0;
    for (int i = 0; i < n; ++i) {
        if (nys == 0 || ys[i] - ys[nys - 1] > eps) {
            ys[nys++] = ys[i];
        }
    }
    for (int s = 0; s + 1 < nys; ++s) {
        float y0 = ys[s];
        float y1 = ys[s + 1];
        float ym = 0.5f * (y0 + y1);
        int na = 0;
        for (int i = 0; i < n; ++i) {
            int j = (i + 1) % n;
            float v0 = v[i];
            float v1 = v[j];
            float lo = v0 < v1 ? v0 : v1;
            float hi = v0 < v1 ? v1 : v0;
            if (!(lo < y1 - eps && hi > y0 + eps) || hi - lo <= eps) {
                continue;
            }
            float denom = v1 - v0;
            float t0 = (y0 - v0) / denom;
            float t1 = (y1 - v0) / denom;
            float tm = (ym - v0) / denom;
            if (t0 < 0.0f) {
                t0 = 0.0f;
            }
            if (t1 < 0.0f) {
                t1 = 0.0f;
            }
            if (t0 > 1.0f) {
                t0 = 1.0f;
            }
            if (t1 > 1.0f) {
                t1 = 1.0f;
            }
            SlabEdge *edge = &active[na++];
            edge->t0 = t0;
            edge->t1 = t1;
            edge->x0 = u[i] + (u[j] - u[i]) * t0;
            edge->x1 = u[i] + (u[j] - u[i]) * t1;
            edge->xm = u[i] + (u[j] - u[i]) * tm;
            edge->ia = poly[i];
            edge->ib = poly[j];
        }
        qsort(active, (size_t)na, sizeof(SlabEdge), cmp_slab);
        if (na % 2) {
            --na;
        }
        for (int i = 0; i + 1 < na; i += 2) {
            if (emit_pair(mesh, vcap, tcap, &active[i], &active[i + 1], positive,
                          normal, lit, two_sided, color) != 0) {
                free(u);
                free(ys);
                free(active);
                return -1;
            }
        }
    }
    free(u);
    free(ys);
    free(active);
    return 0;
}

static float dist3(Vec3 a, Vec3 b)
{
    float dx = a.x - b.x;
    float dy = a.y - b.y;
    float dz = a.z - b.z;
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

static int remember(int **ids, int *n, int *cap, int ix)
{
    for (int i = 0; i < *n; ++i) {
        if ((*ids)[i] == ix) {
            return 0;
        }
    }
    void *fresh = grow(*ids, *n, cap, sizeof(int));
    if (!fresh) {
        return -1;
    }
    *ids = fresh;
    (*ids)[(*n)++] = ix;
    return 0;
}

/* Bits 5 and 6 select the point dashes in FUN_10034260. At the fitted
   camera, 0.02 of the mesh radius is a few pixels. A tighter cloud, such
   as a flare, uses a smaller marker so the dashes stay separate. */
static int sprite_radius(const DbFile *db, const LodHdr *hdr, const Mesh *mesh,
                         float bounds, int draw_hidden, float *out)
{
    int *ids = NULL;
    int n = 0;
    int cap = 0;
    float cap_r = bounds * 0.02f;
    int f;
    if (cap_r < 1e-4f) {
        cap_r = 1e-4f;
    }
    for (f = 0; f < hdr->faces; ++f) {
        const unsigned char *rec = db->data + hdr->fptr + (size_t)f * 0x12u;
        unsigned flags = ru16(rec);
        uint32_t ip = ru32(rec + 4);
        unsigned nvert = ru16(rec + 8);
        unsigned k;
        if ((flags & 2u) && !draw_hidden) {
            continue;
        }
        if ((flags & 0x60u) == 0 || (flags & 0x08u) != 0) {
            continue;
        }
        if (nvert < 1 || !in_range(db->size, ip, (size_t)nvert * 2u)) {
            continue;
        }
        for (k = 0; k < nvert; ++k) {
            unsigned ix = ru16(db->data + ip + k * 2u);
            if (ix >= (unsigned)mesh->nverts) {
                continue;
            }
            if (remember(&ids, &n, &cap, (int)ix) != 0) {
                free(ids);
                fprintf(stderr, "out of memory\n");
                return -1;
            }
        }
    }
    if (n < 2) {
        free(ids);
        *out = cap_r;
        return 0;
    }
    float *nn = malloc((size_t)n * sizeof(float));
    if (!nn) {
        free(ids);
        fprintf(stderr, "out of memory\n");
        return -1;
    }
    for (int i = 0; i < n; ++i) {
        float best = 0.0f;
        int any = 0;
        for (int j = 0; j < n; ++j) {
            float d;
            if (i == j) {
                continue;
            }
            d = dist3(mesh->verts[ids[i]], mesh->verts[ids[j]]);
            if (!any || d < best) {
                best = d;
                any = 1;
            }
        }
        nn[i] = best;
    }
    qsort(nn, (size_t)n, sizeof(float), cmp_float);
    {
        float sized = nn[n / 2] * 0.22f;
        if (sized < 1e-4f || sized > cap_r) {
            sized = cap_r;
        }
        *out = sized;
    }
    free(nn);
    free(ids);
    return 0;
}

/* Bit 6 with bit 5 is the larger fixed dash. Every other point list is the
   small dash, including the depth-scaled lights. */
static int dash_scale(unsigned flags)
{
    if ((flags & 0x40u) != 0 && (flags & 0x20u) != 0) {
        return 2;
    }
    return 1;
}

static int emit_marker(Mesh *mesh, int *vcap, int *tcap, int index, float radius,
                       Rgb color)
{
    static const int faces[8][3] = {
        {0, 2, 4}, {2, 1, 4}, {1, 3, 4}, {3, 0, 4},
        {2, 0, 5}, {1, 2, 5}, {3, 1, 5}, {0, 3, 5}
    };
    Vec3 p = mesh->verts[index];
    float s = radius;
    Vec3 corner[6] = {
        {p.x + s, p.y, p.z}, {p.x - s, p.y, p.z},
        {p.x, p.y + s, p.z}, {p.x, p.y - s, p.z},
        {p.x, p.y, p.z + s}, {p.x, p.y, p.z - s}
    };
    int v[6];
    Vec3 normal = {0, 0, 0};
    for (int i = 0; i < 6; ++i) {
        if (add_vert(mesh, vcap, corner[i], &v[i]) != 0) {
            return -1;
        }
    }
    for (int f = 0; f < 8; ++f) {
        if (add_tri(mesh, tcap, v[faces[f][0]], v[faces[f][1]], v[faces[f][2]],
                    normal, false, true, color) != 0) {
            return -1;
        }
    }
    return 0;
}

static int load_mesh(const DbFile *db, int index, int lod, Mesh *mesh, bool group)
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
    mesh_finish(mesh);
    float bounds = mesh->radius;
    int tcap = 0;
    int *poly = NULL;
    int poly_cap = 0;
    int draw_hidden = 0;
    for (;;) {
        int before = mesh->ntris;
        float base = bounds * 0.02f;
        const unsigned char *faces = db->data + hdr.fptr;
        if (sprite_radius(db, &hdr, mesh, bounds, draw_hidden, &base) != 0) {
            free(poly);
            mesh_free(mesh);
            return -1;
        }
        for (int f = 0; f < hdr.faces; ++f) {
            const unsigned char *rec = faces + (size_t)f * 0x12u;
            unsigned flags = ru16(rec);
            unsigned color = ru16(rec + 2);
            uint32_t ip = ru32(rec + 4);
            unsigned nvert = ru16(rec + 8);
            /* Bit 1 is the hidden half of a control-surface pair. When that
               is every face, draw them so the LOD can still be inspected. */
            if ((flags & 2u) && !draw_hidden) {
                continue;
            }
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
            Rgb rgb = {0.5f, 0.5f, 0.5f};
            if (color < db->footer_count) {
                const unsigned char *c = db->data + db->footer_off + (size_t)color * 6u;
                rgb = (Rgb){c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f};
            }
            /* Bits 5 and 6 are one dash per index, not a filled outline.
               Bit 3 would keep the polygon filler in FUN_10034020. */
            if ((flags & 0x60u) != 0 && (flags & 0x08u) == 0) {
                float radius = base * (float)dash_scale(flags);
                for (int k = 0; k < n; ++k) {
                    if (emit_marker(mesh, &vcap, &tcap, poly[k], radius, rgb) != 0) {
                        free(poly);
                        mesh_free(mesh);
                        return -1;
                    }
                }
                continue;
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
            /* Bit 2 keeps the stored colour. Bit 0 draws the back side too. */
            bool lit = len > 0.0f && (flags & 4u) == 0;
            bool two_sided = (flags & 1u) != 0;
            if (len > 0.0f) {
                normal = (Vec3){nx / len, ny / len, nz / len};
            }
            if (triangulate(mesh, &vcap, &tcap, poly, n, normal, lit, two_sided, rgb) != 0) {
                free(poly);
                mesh_free(mesh);
                return -1;
            }
        }
        if (mesh->ntris > before || draw_hidden) {
            break;
        }
        draw_hidden = 1;
    }
    free(poly);
    if (!mesh->nverts || !mesh->ntris) {
        if (group) {
            mesh_free(mesh);
            return 1;
        }
        fprintf(stderr, "%s LOD %d has no triangles\n", shown(info->name), lod);
        mesh_free(mesh);
        return -1;
    }
    mesh->min_dist = hdr.min_dist;
    mesh->max_dist = hdr.max_dist;
    mesh_finish(mesh);
    return 0;
}

int db_load(const DbFile *db, int index, int lod, Mesh *mesh)
{
    return load_mesh(db, index, lod, mesh, false);
}

void scene_free(Scene *scene)
{
    for (int i = 0; i < scene->nmeshes; ++i) {
        mesh_free(&scene->meshes[i]);
    }
    free(scene->meshes);
    free(scene->instances);
    memset(scene, 0, sizeof *scene);
}

/* Waypoint outlines have a script starting with V<number>. Filling them
   would turn a flight path into a solid polygon across the landscape. */
static bool waypoint(const DbFile *db, uint32_t leaf)
{
    if (!ru16(db->data + leaf + 6) || !in_range(db->size, leaf, 0x24)) {
        return false;
    }
    uint32_t script = ru32(db->data + leaf + 0x20);
    if (!script || !in_range(db->size, script, 4)) {
        return false;
    }
    uint32_t sid = ru32(db->data + script); /* A label takes no arguments. */
    unsigned size = ru16(db->data + 8);
    if (size < 3 || sid > size - 3) {
        return false;
    }
    const unsigned char *symbols = db->data + ru32(db->data + 10);
    if (symbols[sid] != 'V') {
        return false;
    }
    unsigned end = sid + 1;
    while (end < size && symbols[end] >= '0' && symbols[end] <= '9') {
        ++end;
    }
    return end > sid + 1 && end < size && !symbols[end];
}

typedef struct {
    const DbFile *db;
    Scene *scene;
    int lod;
    int *slots;
    int capacity;
    uint32_t path[MAX_DEPTH + 1];
    unsigned visits;
} Builder;

static int add_instance(Builder *b, uint32_t off, Placement transform)
{
    const DbFile *db = b->db;
    Scene *scene = b->scene;
    int index = 0;
    while (index < db->nmeshes && db->meshes[index].leaf != off) {
        ++index;
    }
    if (index == db->nmeshes) {
        return 0; /* No readable LOD. */
    }
    int *slot = &b->slots[index];
    if (*slot == -1) {
        *slot = -2; /* Cache non-drawable leaves too. */
        if (waypoint(db, off)) {
            return 0;
        }
        const uint32_t *levels = db->meshes[index].lod_off;
        int lod = levels[b->lod] ? b->lod : 0;
        while (!levels[lod]) {
            ++lod; /* record_leaf guarantees at least one level. */
        }
        int rc = load_mesh(db, index, lod, &scene->meshes[scene->nmeshes], true);
        if (rc < 0) {
            return -1;
        }
        if (rc == 0) {
            *slot = scene->nmeshes++;
        }
    }
    if (*slot < 0) {
        return 0;
    }
    void *next = grow(scene->instances, scene->ninstances, &b->capacity, sizeof(Instance));
    if (!next) {
        return -1;
    }
    scene->instances = next;
    scene->instances[scene->ninstances++] = (Instance){*slot, transform};
    return 0;
}

/* walk() already checked the node and child array ranges. Here each path
   is a placement, so only ancestors count as cycles. Bound DAG expansion
   independently of the untrusted descendant count. */
static int expand(Builder *b, uint32_t off, Placement transform, int depth)
{
    if (depth > MAX_DEPTH || ++b->visits > 1000000) {
        fprintf(stderr, "database group expansion limit exceeded\n");
        return -1;
    }
    const unsigned char *node = b->db->data + off;
    if (*node == 2) {
        return add_instance(b, off, transform);
    }
    for (int i = 0; i < depth; ++i) {
        if (b->path[i] == off) {
            fprintf(stderr, "cycle at group %#x\n", off);
            return -1;
        }
    }
    b->path[depth] = off;
    unsigned count = ru16(node + 4);
    for (unsigned i = 0; i < count; ++i) {
        const unsigned char *entry = b->db->data + ru32(node + 12) + i * 0x24u;
        Placement child = compose(&transform, entry);
        if (expand(b, ru32(entry + 32), child, depth + 1) != 0) {
            return -1;
        }
    }
    return 0;
}

static void center_group(Scene *scene)
{
    Vec3 lo = {INFINITY, INFINITY, INFINITY};
    Vec3 hi = {-INFINITY, -INFINITY, -INFINITY};
    for (int i = 0; i < scene->ninstances; ++i) {
        const Instance *inst = &scene->instances[i];
        const Mesh *mesh = &scene->meshes[inst->mesh];
        Vec3 c = place(&inst->placement, mesh->center);
        float r = mesh->radius;
        lo.x = fminf(lo.x, c.x - r);
        lo.y = fminf(lo.y, c.y - r);
        lo.z = fminf(lo.z, c.z - r);
        hi.x = fmaxf(hi.x, c.x + r);
        hi.y = fmaxf(hi.y, c.y + r);
        hi.z = fmaxf(hi.z, c.z + r);
    }
    scene->center = (Vec3){(lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2};
}

static void extend_bounds(Scene *scene, int first)
{
    for (int i = first; i < scene->ninstances; ++i) {
        const Instance *inst = &scene->instances[i];
        const Mesh *mesh = &scene->meshes[inst->mesh];
        Vec3 c = place(&inst->placement, mesh->center);
        scene->extent = fmaxf(scene->extent, dist3(c, scene->center) + mesh->radius);
    }
}

static int append_group(Builder *b, const DbFile *db, uint32_t off, Placement transform)
{
    b->db = db;
    b->slots = malloc((size_t)db->nmeshes * sizeof(int));
    if (!b->slots) {
        return -1;
    }
    for (int i = 0; i < db->nmeshes; ++i) {
        b->slots[i] = -1;
    }
    int before = b->scene->ninstances;
    int rc = expand(b, off, transform, 0);
    free(b->slots);
    return rc == 0 && b->scene->ninstances > before ? 0 : -1;
}

int db_load_group(const DbFile *db, const char *name, int lod,
                  const DbFile *terrain, Scene *scene)
{
    scene_free(scene);
    int group = 0;
    while (group < db->ngroups && strcmp(db->groups[group].name, name) != 0) {
        ++group;
    }
    if (group == db->ngroups || lod < 0 || lod > 2) {
        fprintf(stderr, "invalid group or LOD: %s (%d)\n", name, lod);
        return -1;
    }
    Builder b = {.scene = scene, .lod = lod};
    size_t count = (size_t)db->nmeshes + (terrain ? terrain->nmeshes : 0);
    scene->meshes = calloc(count, sizeof(Mesh));
    const DbGroupInfo *info = &db->groups[group];
    if (!scene->meshes ||
        append_group(&b, db, info->offset, terrain ? info->world : identity) != 0) {
        fprintf(stderr, "cannot draw group %s\n", name);
        scene_free(scene);
        return -1;
    }
    scene->group = true;
    center_group(scene);
    extend_bounds(scene, 0);
    scene->radius = scene->extent;
    if (terrain) {
        int first = scene->ninstances;
        if (append_group(&b, terrain, ru32(terrain->data + 4), identity) != 0) {
            fprintf(stderr, "cannot draw terrain database\n");
            scene_free(scene);
            return -1;
        }
        extend_bounds(scene, first);
    }
    return 0;
}
